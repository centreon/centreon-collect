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

#ifndef CCB_REMOTE_API_HH
#define CCB_REMOTE_API_HH

#include <map>
#include <memory>
#include <string>

namespace com::centreon::broker {

/**
 * @brief HTTP/JSON API of the central cbd used by the web to send external
 * commands and configuration files to pollers over their BBDO stream.
 *
 * Contract: gls contracts.md section 1 (PoC). Enabled by the `remote_api`
 * object of the Broker configuration.
 */
class remote_api {
 public:
  /**
   * @brief Start the API if the configuration params contain `remote_api`.
   *
   * @param params Broker configuration params (unknown keys of centreonBroker).
   * @param config_file Path of the cbd configuration file (argv): a
   * deployment to the own poller that carries a broker file of the same
   * basename replaces it before cbd reloads.
   *
   * @return true if the API is started.
   */
  static bool load(const std::map<std::string, std::string>& params,
                   const std::string& config_file = {});

  /**
   * @brief Stop the API and fail its pending requests.
   */
  static void unload();
};

}  // namespace com::centreon::broker

#endif  // !CCB_REMOTE_API_HH
