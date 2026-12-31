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

#include "com/centreon/broker/config/endpoint_params.hh"

#include "com/centreon/common/file_system.hh"
#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::broker;
using com::centreon::exceptions::msg_fmt;

namespace com::centreon::broker::config::params {

/**
 * @brief String parameter of an endpoint.
 *
 * @param cfg endpoint configuration
 * @param key parameter name
 * @param def value when the parameter is absent
 * @return the parameter value, or def
 */
std::string get_string(const config::endpoint& cfg,
                       const std::string& key,
                       const std::string& def) {
  auto it = cfg.params.find(key);
  return it == cfg.params.end() ? def : it->second;
}

/**
 * @brief Unsigned integer parameter of an endpoint.
 *
 * @param cfg endpoint configuration
 * @param key parameter name
 * @param def value when the parameter is absent
 * @param module name of the module, prefix of the error message
 * @return the parameter value, or def
 * @throw msg_fmt if the value is not a number
 */
uint32_t get_uint(const config::endpoint& cfg,
                  const std::string& key,
                  uint32_t def,
                  std::string_view module) {
  auto it = cfg.params.find(key);
  if (it == cfg.params.end())
    return def;
  uint32_t out = 0;
  if (!absl::SimpleAtoi(it->second, &out))
    throw msg_fmt("{}: '{}' must be numeric for endpoint '{}'", module, key,
                  cfg.name);
  return out;
}

/**
 * @brief Boolean parameter of an endpoint.
 *
 * @param cfg endpoint configuration
 * @param key parameter name
 * @param def value when the parameter is absent
 * @param module name of the module, prefix of the error message
 * @return the parameter value, or def
 * @throw msg_fmt if the value is not a boolean
 */
bool get_bool(const config::endpoint& cfg,
              const std::string& key,
              bool def,
              std::string_view module) {
  auto it = cfg.params.find(key);
  if (it == cfg.params.end())
    return def;
  bool out = def;
  if (!absl::SimpleAtob(it->second, &out))
    throw msg_fmt("{}: '{}' must be a boolean for endpoint '{}'", module, key,
                  cfg.name);
  return out;
}

/**
 * @brief Content of the file named by a parameter of an endpoint.
 *
 * @param cfg endpoint configuration
 * @param key parameter name, its value is a file path
 * @param module name of the module, prefix of the error message
 * @return the file content, or an empty string if the parameter is absent or
 * empty
 * @throw msg_fmt if the file cannot be read
 */
std::string read_file(const config::endpoint& cfg,
                      const std::string& key,
                      std::string_view module) {
  const std::string path = get_string(cfg, key, "");
  if (path.empty())
    return {};
  try {
    return com::centreon::common::read_file_content(path);
  } catch (const std::exception& e) {
    throw msg_fmt("{}: cannot read '{}' for endpoint '{}': {}", module, key,
                  cfg.name, e.what());
  }
}

}  // namespace com::centreon::broker::config::params
