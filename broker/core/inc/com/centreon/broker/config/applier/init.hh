/**
 * Copyright 2011, 2021-2024 Centreon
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

#ifndef CCB_CONFIG_APPLIER_INIT_HH_
#define CCB_CONFIG_APPLIER_INIT_HH_

#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/common/pool.hh"

namespace com::centreon::broker::config::applier {

enum applier_state { not_started, initialized, finished };
extern std::atomic<applier_state> mode;
void deinit();
void init_singletons(size_t event_queues_total_size);

/**
 * @brief Load necessary structures. It initializes exactly the same structures
 * as init(const config::state& conf) just with detailed parameters.
 *
 * @tparam State The applier state: broker_state for cbd, cbmod_state for cbmod.
 * @param n_thread number of threads in the pool.
 * @param name The broker name to give to this cbd instance.
 * @param event_queues_total_size The maximum total size of the queue files.
 */
template <typename State>
void init(size_t n_thread,
          const std::string& name [[maybe_unused]],
          size_t event_queues_total_size) {
  com::centreon::common::pool::set_pool_size(n_thread);
  state::load(std::make_unique<State>());
  init_singletons(event_queues_total_size);
}

/**
 * @brief Load necessary structures.
 *
 * @tparam State The applier state: broker_state for cbd, cbmod_state for cbmod.
 * @param conf The configuration used for the initialization.
 */
template <typename State>
void init(const config::state& conf) {
  init<State>(conf.pool_size(), conf.broker_name(),
              conf.event_queues_total_size());
}

}  // namespace com::centreon::broker::config::applier

#endif /* !CCB_CONFIG_APPLIER_INIT_HH_ */
