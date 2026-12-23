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

#ifndef CENTREON_AGENT_DIAGNOSTIC_HH
#define CENTREON_AGENT_DIAGNOSTIC_HH

#include "agent.pb.h"
#include "config.hh"
#include "service_account.hh"

namespace com::centreon::agent {

/**
 * @brief Runs the checks of `centagent --diagnostic` (agent/doc/diagnostic.md)
 * and reports a verdict for each step.
 *
 * It runs instead of the agent, before any io_context is started: every step
 * is synchronous and bounded by a timeout. Nothing is persisted: a CA
 * downloaded from a fingerprint is only kept in memory.
 */
class diagnostic {
 public:
  /**
   * @brief Timeouts of the network steps, and the file where the CA
   * bootstrap writes a downloaded CA (empty: the default path of the
   * platform), and the account whose rights are checked (null: the account
   * of the agent service). Set by the tests.
   */
  struct options {
    std::chrono::seconds connect = std::chrono::seconds(5);
    std::chrono::seconds exchange = std::chrono::seconds(30);
    std::chrono::seconds incoming_connection = std::chrono::seconds(60);
    // reverse mode: wait for a complete configuration after an empty one
    std::chrono::seconds empty_configuration = std::chrono::seconds(5);
    std::filesystem::path bootstrap_ca_path;
    std::shared_ptr<service_account> account;
  };

  /**
   * @brief where the configuration comes from
   */
  struct config_source {
    // JSON file, or key under HKEY_LOCAL_MACHINE when json_file is false
    std::string reference;
    bool json_file = true;
    // Windows service whose account rights are computed (unused on Linux)
    std::string service_name;
  };

  enum class e_tcp_result { connected, timeout, refused, unresolved, error };

 private:
  const config& _conf;
  const config_source _source;
  // receives the verdicts shown to the user
  const std::shared_ptr<spdlog::logger> _report;
  // receives the details of the gRPC and TLS layers
  const std::shared_ptr<spdlog::logger> _logger;
  const options _options;

  std::string _cert;
  std::string _key;
  std::string _ca;
  std::shared_ptr<service_account> _account;
  bool _success = true;

  void _ok(const std::string& message);
  void _info(const std::string& message);
  void _warn(const std::string& message);
  bool _fail(const std::string& message);

  void _load_account();
  bool _check_custom_checks();
  bool _check_log_file();
  bool _check_token();
  bool _check_tls_files();

  bool _run_client();
  bool _run_client_tls();
  bool _run_client_skip_verify_ca();
  bool _run_client_skip_verify_host();
  bool _uses_ca_name() const;
  bool _ca_name_not_in_certificate();
  bool _check_ca_persistence();
  bool _run_server();

  std::shared_ptr<common::grpc::grpc_config> _grpc_conf(
      common::grpc::grpc_config::e_security_mode mode) const;
  bool _probe(common::grpc::grpc_config::e_security_mode mode) const;
  bool _exchange(const std::shared_ptr<common::grpc::grpc_config>& conf);
  bool _check_received_configuration(const AgentConfiguration& conf);

 public:
  diagnostic(const config& conf,
             config_source source,
             std::shared_ptr<spdlog::logger> report,
             std::shared_ptr<spdlog::logger> logger,
             const options& options);

  diagnostic(const config& conf,
             config_source source,
             std::shared_ptr<spdlog::logger> report,
             std::shared_ptr<spdlog::logger> logger)
      : diagnostic(conf,
                   std::move(source),
                   std::move(report),
                   std::move(logger),
                   options{}) {}

  bool run();

  static e_tcp_result tcp_connect(const std::string& endpoint,
                                  std::chrono::milliseconds timeout,
                                  std::string& error);
};

namespace diagnostic_detail {
/**
 * @brief Split an endpoint "host:port" at its last colon.
 */
std::pair<std::string, std::string> split_endpoint(const std::string& endpoint);
}  // namespace diagnostic_detail

/**
 * @brief Entry point of `centagent --diagnostic`: loads the configuration,
 * runs the diagnostic and prints its report on stdout.
 *
 * @param source JSON file (both platforms) or registry key (Windows) of the
 * configuration
 * @return process exit code: 0 when every step passed, 1 otherwise
 */
int run_diagnostic(const diagnostic::config_source& source);

}  // namespace com::centreon::agent

#endif
