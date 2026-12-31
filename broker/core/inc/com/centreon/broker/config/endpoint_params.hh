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

#ifndef CCB_CONFIG_ENDPOINT_PARAMS_HH
#define CCB_CONFIG_ENDPOINT_PARAMS_HH

#include "com/centreon/broker/config/endpoint.hh"

/**
 * @brief Typed readers of the parameters of an endpoint, for the factories of
 * the modules. Every error names the module, the key and the endpoint.
 */
namespace com::centreon::broker::config::params {

std::string get_string(const config::endpoint& cfg,
                       const std::string& key,
                       const std::string& def);

uint32_t get_uint(const config::endpoint& cfg,
                  const std::string& key,
                  uint32_t def,
                  std::string_view module);

bool get_bool(const config::endpoint& cfg,
              const std::string& key,
              bool def,
              std::string_view module);

std::string read_file(const config::endpoint& cfg,
                      const std::string& key,
                      std::string_view module);

}  // namespace com::centreon::broker::config::params

#endif  // !CCB_CONFIG_ENDPOINT_PARAMS_HH
