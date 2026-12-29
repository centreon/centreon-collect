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

#ifndef CCB_CONFIG_APPLIER_BROKER_STATE_HH
#define CCB_CONFIG_APPLIER_BROKER_STATE_HH

#include "com/centreon/broker/config/applier/state.hh"

namespace com::centreon::broker::config::applier {
/**
 *  @class broker_state broker_state.hh
 * "com/centreon/broker/config/applier/broker_state.hh"
 *  @brief Applier state of cbd.
 *
 *  It knows where the configurations of the pollers are.
 */
class broker_state : public state {
  /* Configuration cache directory used by php. We can find there all the
   * pollers configurations. */
  std::filesystem::path _config_cache_dir;

  /* Pollers configurations known by Broker. These directories are copies from
   * the _config_cache_dir and are copied once Broker has written them in the
   * storage database. */
  std::filesystem::path _pollers_config_dir;

  /* Currently, this is the poller configurations known by this instance of
   * Broker. It is updated during neb::instance and
   * bbdo::pb_engine_configuration messages. And it is used in unified_sql
   * stream when the neb::pb_instance_configuration is handled. */
  absl::flat_hash_map<uint64_t, std::string> _engine_configuration
      ABSL_GUARDED_BY(_connected_peers_m);

 protected:
  void _apply_config_dirs(const config::state& s,
                          const std::filesystem::path& cache_dir) override;

 public:
  broker_state();
  static broker_state& instance();
  std::unique_ptr<bbdo::stream> new_bbdo_stream(
      bool is_input,
      bool grpc_serialized,
      const std::list<std::shared_ptr<io::extension>>& extensions) override;
  const std::filesystem::path& config_cache_dir() const noexcept;
  void set_config_cache_dir(const std::filesystem::path& config_cache_dir);
  const std::filesystem::path& pollers_config_dir() const noexcept;
  void set_pollers_config_dir(const std::filesystem::path& pollers_conf_dir);
  void set_engine_configuration(uint64_t poller_id, const std::string& conf);
  std::string engine_configuration(uint64_t poller_id) const;
};
}  // namespace com::centreon::broker::config::applier

#endif  // !CCB_CONFIG_APPLIER_BROKER_STATE_HH
