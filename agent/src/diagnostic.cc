/**
 * Copyright 2026 Centreon
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 */

#include "diagnostic.hh"

#include <spdlog/sinks/stdout_color_sinks.h>

#include "agent_info.hh"
#include "grpc_ca_bootstrap.hh"
#include "log.hh"

#include "com/centreon/common/process/process.hh"
#include "common/crypto/jwt.hh"

namespace com::centreon::agent {

using common::grpc::grpc_config;
using diagnostic_detail::split_endpoint;
using exceptions::msg_fmt;

/**
 * @brief Split an endpoint "host:port" at its last colon.
 */
std::pair<std::string, std::string> diagnostic_detail::split_endpoint(
    const std::string& endpoint) {
  size_t colon = endpoint.rfind(':');
  if (colon == std::string::npos) {
    return {endpoint, ""};
  }
  return {endpoint.substr(0, colon), endpoint.substr(colon + 1)};
}

namespace {

/**
 * @brief Format a token expiration date in UTC.
 */
std::string format_expiration(std::chrono::system_clock::time_point exp) {
  if (exp == std::chrono::system_clock::time_point::max()) {
    return "never";
  }
  return fmt::format("{:%Y-%m-%d %H:%M:%S} UTC",
                     std::chrono::time_point_cast<std::chrono::seconds>(exp));
}

}  // namespace

/**
 * @brief Construct a new diagnostic object, and read the TLS files of the
 * configuration
 *
 * @param conf agent configuration to check
 * @param source JSON file or registry key (Windows) the configuration comes
 * from
 * @param report logger that receives the verdicts
 * @param logger logger that receives the details of the gRPC and TLS layers
 * @param options timeouts of the network steps and path of a bootstrapped CA
 */
diagnostic::diagnostic(const config& conf,
                       config_source source,
                       std::shared_ptr<spdlog::logger> report,
                       std::shared_ptr<spdlog::logger> logger,
                       const options& options)
    : _conf(conf),
      _source(std::move(source)),
      _report(std::move(report)),
      _logger(std::move(logger)),
      _options(options) {
  _cert = read_file_content(_conf.get_public_cert_file(), _logger);
  _key = read_file_content(_conf.get_private_key_file(), _logger);
  _ca = read_file_content(_conf.get_ca_certificate_file(), _logger);
}

void diagnostic::_ok(const std::string& message) {
  SPDLOG_LOGGER_INFO(_report, "[ OK ] {}", message);
}

void diagnostic::_info(const std::string& message) {
  SPDLOG_LOGGER_INFO(_report, "[INFO] {}", message);
}

void diagnostic::_warn(const std::string& message) {
  SPDLOG_LOGGER_WARN(_report, "[WARN] {}", message);
}

/**
 * @brief report a failed step; the overall result becomes a failure
 *
 * @return false, so that a step can `return _fail(...)`
 */
bool diagnostic::_fail(const std::string& message) {
  _success = false;
  SPDLOG_LOGGER_ERROR(_report, "[FAIL] {}", message);
  return false;
}

/**
 * @brief run every step of the diagnostic
 *
 * @return true when every step passed
 */
bool diagnostic::run() {
  _load_account();

  if (_check_custom_checks() && _check_log_file() && _check_token()) {
    if (_conf.use_reverse_connection()) {
      _run_server();
    } else {
      _run_client();
    }
  }

  if (_success) {
    _ok("diagnostic passed: the agent should work with this configuration");
  } else {
    SPDLOG_LOGGER_ERROR(_report,
                        "[FAIL] diagnostic failed: fix the problems above and "
                        "run the diagnostic again");
  }
  return _success;
}

/**
 * @brief find the account whose rights are checked: the one of the agent
 * service, or the current one when it can't be found
 */
void diagnostic::_load_account() {
  _account = _options.account;
  if (!_account) {
    std::string error;
    _account = service_account::load_service(_source.service_name, error);
    if (!_account) {
      _account = service_account::current_user();
      _warn(fmt::format("{} => the rights on files are checked for {}", error,
                        _account->name()));
    }
  }
  _info(fmt::format(
      "the rights on files are computed for the account {} from their "
      "permissions ({})",
      _account->name(), _account->limits()));
}

/**
 * @brief the custom check file, when configured, is readable, well formed,
 * and the programs given by absolute path exist (a missing one is a warning)
 */
bool diagnostic::_check_custom_checks() {
  const std::filesystem::path& path = _conf.get_path_to_custom_checks();
  if (path.empty()) {
    _ok("no custom check file configured");
    return true;
  }
  std::string error;
  if (!_account->can_read(path, error)) {
    return _fail(fmt::format(
        "the custom check file {} is not readable by the account {}: {}",
        path.string(), _account->name(), error));
  }
  config copy(_conf);
  if (!copy.read_custom_checks()) {
    return _fail(
        fmt::format("the custom check file {} is malformed: each line must be "
                    "<name>=<command>",
                    path.string()));
  }
  for (const auto& [name, command] : copy.get_custom_checks()) {
    // only the checks using this command fail: the agent still works
    try {
      auto args = common::process<false>::parse_cmd_line(command);
      std::filesystem::path exe(args->get_exe_path());
      std::error_code ec;
      if (exe.is_absolute() && !std::filesystem::exists(exe, ec)) {
        _warn(fmt::format(
            "custom check {} of {}: program {} does not exist, the checks "
            "using it will fail",
            name, path.string(), exe.string()));
      } else if (exe.is_absolute() && !_account->can_execute(exe, error)) {
        _warn(fmt::format(
            "custom check {} of {}: program {} can't be run by the account "
            "{}, the checks using it will fail: {}",
            name, path.string(), exe.string(), _account->name(), error));
      }
    } catch (const std::exception& e) {
      _warn(fmt::format(
          "custom check {} of {}: bad command line, the checks using it will "
          "fail: {}",
          name, path.string(), e.what()));
    }
  }
  _ok(fmt::format("custom check file {} is readable ({} custom checks)",
                  path.string(), copy.get_custom_checks().size()));
  return true;
}

/**
 * @brief when the agent logs to a file, this file can be written
 */
bool diagnostic::_check_log_file() {
  if (_conf.get_log_type() != config::to_file) {
    _ok("the agent does not log to a file");
    return true;
  }
  if (_conf.get_log_file().empty()) {
    _warn(
        "log_type is file but log_file is empty: the agent will not log to a "
        "file");
    return true;
  }
  std::string error;
  if (!_account->can_write(_conf.get_log_file(), error)) {
    return _fail(fmt::format(
        "the agent can't write its log file {}: {} => check the permissions "
        "for the account {}",
        _conf.get_log_file().string(), error, _account->name()));
  }
  _ok(fmt::format("log file {} is writable", _conf.get_log_file().string()));
  return true;
}

/**
 * @brief the configured tokens are valid JWT and not expired
 */
bool diagnostic::_check_token() {
  std::vector<std::string> tokens;
  if (_conf.use_reverse_connection()) {
    if (_conf.get_trusted_tokens()) {
      tokens.assign(_conf.get_trusted_tokens()->begin(),
                    _conf.get_trusted_tokens()->end());
    }
  } else if (!_conf.get_token().empty()) {
    tokens.push_back(_conf.get_token());
  }

  if (tokens.empty()) {
    _ok("no token configured");
    return true;
  }

  for (const std::string& token : tokens) {
    try {
      common::crypto::jwt jwt(token);
      if (jwt.get_exp() < std::chrono::system_clock::now()) {
        return _fail(fmt::format(
            "the token of the agent expired on {} => create a new token in "
            "Centreon and set it in the agent configuration",
            format_expiration(jwt.get_exp())));
      }
      _ok(fmt::format("the token of the agent is valid, expiration: {}",
                      format_expiration(jwt.get_exp())));
    } catch (const std::exception& e) {
      return _fail(fmt::format("the token of the agent is not a valid JWT: {}",
                               e.what()));
    }
  }
  return true;
}

/**
 * @brief the TLS files of the configuration can be read
 */
bool diagnostic::_check_tls_files() {
  auto check_file = [this](const std::filesystem::path& path,
                           const std::string& content, std::string_view key) {
    if (path.empty()) {
      return true;
    }
    std::string error;
    if (!_account->can_read(path, error)) {
      return _fail(fmt::format("{} {} is not readable by the account {}: {}",
                               key, path.string(), _account->name(), error));
    }
    if (content.empty()) {
      return _fail(
          fmt::format("{} {} is empty or can't be read", key, path.string()));
    }
    return true;
  };
  return check_file(_conf.get_public_cert_file(), _cert, "public_cert") &&
         check_file(_conf.get_private_key_file(), _key, "private_key") &&
         check_file(_conf.get_ca_certificate_file(), _ca, "ca_certificate");
}

/**
 * @brief gRPC configuration of the agent with another security mode and the
 * CA currently known by the diagnostic
 */
std::shared_ptr<grpc_config> diagnostic::_grpc_conf(
    grpc_config::e_security_mode mode) const {
  // ca_name replaces the expected server name only in insecure mode
  const std::string& ca_name =
      _conf.get_security_mode() == grpc_config::TLS_INSECURE
          ? _conf.get_ca_name()
          : std::string();
  return std::make_shared<grpc_config>(
      _conf.get_endpoint(), mode, _cert, _key, _ca, ca_name, true, 30,
      _conf.get_second_max_reconnect_backoff(), _conf.get_max_message_length(),
      _conf.get_token(), _conf.get_trusted_tokens(),
      _conf.get_ca_fingerprint());
}

/**
 * @brief an empty configuration means that Engine doesn't know the host
 */
bool diagnostic::_check_received_configuration(const AgentConfiguration& conf) {
  if (conf.services_size() == 0) {
    return _fail(fmt::format(
        "connection established, but the host {} is not configured in "
        "Centreon for this poller => create the host with this name, or set "
        "host in the agent configuration, then export the poller "
        "configuration",
        _conf.get_host()));
  }
  _ok(fmt::format("configuration received from Engine: {} checks for host {}",
                  conf.services_size(), _conf.get_host()));
  return true;
}

int run_diagnostic(const diagnostic::config_source& source) {
  std::shared_ptr<spdlog::logger> report =
      spdlog::stdout_color_mt("centagent-diagnostic");
  // same date and time as log_v2
  report->set_pattern("[%Y-%m-%dT%H:%M:%S.%e%z] %^%v%$");
  report->set_level(spdlog::level::trace);

  // details of the gRPC and TLS layers, and global SPDLOG_* macros
  std::shared_ptr<spdlog::logger> details =
      spdlog::stdout_color_mt("centreon-monitoring-agent");
  details->set_pattern("[%Y-%m-%dT%H:%M:%S.%e%z]        %^[%l]%$ %v");
  details->set_level(spdlog::level::warn);
  spdlog::set_default_logger(details);
  g_logger = details;
  set_grpc_logger();

  try {
    if (source.json_file) {
      config::load(config::json_file, source.reference);
    } else {
      config::load(source.reference);
    }
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(report,
                        "[FAIL] the configuration {} is not correct: {}",
                        source.reference, e.what());
    return 1;
  }
  SPDLOG_LOGGER_INFO(report, "[ OK ] configuration {} parsed",
                     source.reference);

  const config& conf = config::instance();
  details->set_level(std::min(conf.get_log_level(), spdlog::level::warn));

  read_os_version();

  diagnostic diag(conf, source, report, details);
  return diag.run() ? 0 : 1;
}

}  // namespace com::centreon::agent
