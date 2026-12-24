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

#ifndef CCB_OTLP_ENDPOINT_PARAMS_HH
#define CCB_OTLP_ENDPOINT_PARAMS_HH

#include "com/centreon/broker/config/endpoint.hh"
#include "com/centreon/common/grpc/grpc_config.hh"

/**
 * @brief Readers of the endpoint parameters shared by the modules that export
 * to an OTLP collector (otlp, stats_exporter). Built into the static library
 * otlp_transport. Every error names the module, the endpoint and the key.
 */
namespace com::centreon::broker::otlp::params {

std::string get_string(const config::endpoint& cfg,
                       const std::string& key,
                       const std::string& def);

uint32_t get_uint(const config::endpoint& cfg,
                  const std::string& key,
                  uint32_t def,
                  std::string_view module = "otlp");

bool get_bool(const config::endpoint& cfg,
              const std::string& key,
              bool def,
              std::string_view module = "otlp");

std::string read_tls_file(const config::endpoint& cfg,
                          const std::string& key,
                          std::string_view module = "otlp");

com::centreon::common::grpc::grpc_config::pointer parse_grpc_config(
    const config::endpoint& cfg,
    std::string_view module = "otlp");

}  // namespace com::centreon::broker::otlp::params

#endif  // !CCB_OTLP_ENDPOINT_PARAMS_HH
