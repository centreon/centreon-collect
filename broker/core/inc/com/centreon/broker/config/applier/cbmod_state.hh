/**
 * Copyright 2026 Centreon
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 */

#ifndef CCB_CONFIG_APPLIER_CBMOD_STATE_HH
#define CCB_CONFIG_APPLIER_CBMOD_STATE_HH

#include "com/centreon/broker/config/applier/state.hh"

namespace com::centreon::broker::config::applier {
/**
 *  @class cbmod_state cbmod_state.hh
 * "com/centreon/broker/config/applier/cbmod_state.hh"
 *  @brief Applier state of cbmod.
 *
 *  It knows where the Engine configuration is and which Brokers need it.
 */
class cbmod_state : public state {
  /* Directory containing the Engine configuration. */
  std::filesystem::path _engine_config_dir;

 protected:
  void _apply_config_dirs(const config::state& s,
                          const std::filesystem::path& cache_dir) override;

 public:
  cbmod_state();
  std::unique_ptr<bbdo::stream> new_bbdo_stream(
      bool is_input,
      bool grpc_serialized,
      const std::list<std::shared_ptr<io::extension>>& extensions) override;
  const std::filesystem::path& engine_config_dir() const noexcept;
  void set_engine_config_dir(const std::filesystem::path& dir);
  void set_broker_needs_update(uint64_t poller_id,
                               const std::string& poller_name,
                               const std::string& broker_name,
                               common::PeerType peer_type,
                               bool need_update)
      ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  void set_peers_ready() ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  bool broker_needs_update(uint64_t poller_id,
                           const std::string& poller_name,
                           const std::string& broker_name) const;
  bool broker_needs_update() const;
};
}  // namespace com::centreon::broker::config::applier

#endif  // !CCB_CONFIG_APPLIER_CBMOD_STATE_HH
