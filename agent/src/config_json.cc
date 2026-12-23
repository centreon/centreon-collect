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

#include <rapidjson/document.h>

#include "com/centreon/common/rapidjson_helper.hh"
#include "com/centreon/common/utf8.hh"
#include "config.hh"

using namespace com::centreon::agent;
using com::centreon::common::rapidjson_helper;

const std::string_view config::config_schema(R"(
{
    "$schema": "http://json-schema.org/draft-04/schema#",
    "title": "agent config",
    "properties": {
        "host": {
            "description": "Name of the host as it is configured in centreon. If omitted, the system hostname will be used",
            "type": "string",
            "minLength": 1
        },
        "host_template": {
            "description": "type of host such as linux_web_server ...",
            "type": "string"
        },
        "endpoint": {
            "description": "Endpoint where agent has to connect to on the poller side or listening endpoint on the agent side in case of reverse_connection",
            "type": "string",
            "pattern": "[\\w\\.:]+:\\w+"
        },
        "encryption": {
            "description": "full: mean tls secure connection , insecure: tls without server certificate verification, no: plain text",
            "enum": ["full", "insecure", "no"]
        },
        "public_cert": {
            "description": "Path of the public certificate file .crt",
            "type": "string"
        },
        "private_key": {
            "description": "Path of the SSL private key file .key",
            "type": "string"
        },
        "ca_certificate": {
            "description": "Path of the SSL CA file .crt",
            "type": "string"
        },
        "ca": {
            "description": "Path of the SSL CA file .crt",
            "type": "string"
        },
        "ca_name": {
            "description": "CA Common Name (CN). This is used to verify the server certificate. Don't use it if unsure.",
            "type": "string"
        },
        "ca_common_name": {
            "description": "CA Common Name (CN). This is used to verify the server certificate. Don't use it if unsure.",
            "type": "string"
        },
        "fingerprint": {
            "description": "Expected SHA256 fingerprint of the CA certificate. If provided without ca_certificate, the agent will retrieve the CA from the server using insecure TLS.",
            "type": "string"
        },
        "reversed_grpc_streaming": {
            "description": "Set to true to make Engine connect to the agent. Requires the agent to be configured as a server. Default: false",
            "type": "boolean"
        },
        "log_level": {
            "description": "Minimal severity level to log, may be critical, error, warning, info, debug, trace",
            "type": "string",
            "pattern": "critical|error|warning|info|debug|trace"
        },
        "log_type": {
            "description": "Define whether logs must be sent to the standard output (stdout) or to a log file (file). A path will be required in log_file field if 'file' is chosen. Default: stdout",
            "type": "string",
            "pattern": "stdout|file"
        },
        "log_file": {
            "description": "Path of the log file. Mandatory if log_type is 'file'",
            "type": "string",
            "minLength": 5
        },
        "log_max_file_size": {
            "description:": "Maximum size (in megabytes) of the log file before it is rotated. To be valid, log_max_files must be also be supplied",
            "type": "integer",
            "min": 1
        },
        "log_max_files": {
            "description:": "Maximum number of log files to keep. Excess files will be deleted. To be valid, log_max_file_size must be also be supplied",
            "type": "integer",
            "min": 1
        },
        "second_max_reconnect_backoff": {
            "description": "Maximum time between subsequent connection attempts, in seconds. Default: 60s",
            "type": "integer",
            "min": 0
        },
        "max_message_length": {
            "description": "maximum protobuf message length in Mo",
            "type": "integer",
            "minimum": 4
        },"token":{
            "description": "key for token",
            "type": "string"
        },"custom_check_file":{
          "description": "path to custom checks",
          "type": "string"
        }
    },
    "required": [
        "endpoint"
    ],
    "allOf": [
        { "not": { "required": ["ca_common_name", "ca_name"] } },
        { "not": { "required": ["ca", "ca_certificate"] } }
    ],
    "type": "object"
}

)");

/**
 * @brief Construct a new config::config object from a JSON file, on every
 * platform: Linux reads its configuration from it, Windows only for
 * --diagnostic
 *
 * @param path path of the JSON file
 */
config::config(json_file_t, const std::string& path) {
  static common::json_validator validator(config_schema);
  rapidjson::Document file_content_d;
  try {
    file_content_d = rapidjson_helper::read_from_file(path);
  } catch (const std::exception& e) {
    SPDLOG_ERROR("incorrect json file{}: {} ", path, e.what());
    throw;
  }

  common::rapidjson_helper json_config(file_content_d);

  try {
    json_config.validate(validator);
  } catch (const std::exception& e) {
    SPDLOG_ERROR("forbidden values in agent config: {}", e.what());
    throw;
  }

  _endpoint = json_config.get_string("endpoint");

  // pattern schema doesn't work so we do it ourselves
  if (!RE2::FullMatch(_endpoint, "[\\w\\.\\-:]+:\\w+")) {
    throw exceptions::msg_fmt(
        "bad format for endpoint {}, it must match the regex: "
        "[\\w\\.\\-:]+:\\w+",
        _endpoint);
  }
  _log_level =
      spdlog::level::from_str(json_config.get_string("log_level", "info"));
  _log_type = !strcmp(json_config.get_string("log_type", "stdout"), "file")
                  ? to_file
                  : to_stdout;
  _log_file = json_config.get_string("log_file", "");
  _log_max_file_size = json_config.get_unsigned("log_max_file_size", 0);
  _log_max_files = json_config.get_unsigned("log_max_files", 0);

  const std::string& encryption = json_config.get_string("encryption", "no");
  if (encryption == "full") {
    _security_mode = common::grpc::grpc_config::TLS_SECURE;
  } else if (encryption == "insecure") {
    _security_mode = common::grpc::grpc_config::TLS_INSECURE;
  } else {
    _security_mode = common::grpc::grpc_config::NONE;
  }

  _public_cert_file = json_config.get_string("public_cert", "");
  _private_key_file = json_config.get_string("private_key", "");
  _ca_certificate_file = json_config.get_string("ca", "");
  if (_ca_certificate_file.empty()) {
    _ca_certificate_file = json_config.get_string("ca_certificate", "");
  }
  _ca_name = json_config.get_string("ca_common_name", "");
  if (_ca_name.empty()) {
    _ca_name = json_config.get_string("ca_name", "");
  }
  _ca_fingerprint = json_config.get_string("fingerprint", "");
  // host and host_template are sent in protobuf strings that must be UTF-8
  _host = common::ensure_utf8(json_config.get_string("host", ""));
  if (_host.empty()) {
    _host = common::ensure_utf8(boost::asio::ip::host_name());
  }

#ifdef _WIN32
  constexpr const char* default_host_template =
      "OS-Windows-Centreon-Monitoring-Agent-custom";
#else
  constexpr const char* default_host_template =
      "OS-Linux-Centreon-Monitoring-Agent-custom";
#endif
  _host_template = common::ensure_utf8(
      json_config.get_string("host_template", default_host_template));

  _reverse_connection = json_config.get_bool("reversed_grpc_streaming", false);
  _second_max_reconnect_backoff =
      json_config.get_unsigned("second_max_reconnect_backoff", 60);
  _max_message_length =
      json_config.get_unsigned("max_message_length", 4) * 1024 * 1024;

  if (json_config.has_member("token")) {
    std::string token = json_config.get_string("token");
    if (_reverse_connection) {
      _trusted_tokens =
          std::make_shared<const absl::flat_hash_set<std::string>>(
              absl::flat_hash_set<std::string>{token});
    } else {
      _token = token;
    }
  }

  if (json_config.has_member("custom_check_file")) {
    _path_to_custom_checks = json_config.get_string("custom_check_file");
  }
}
