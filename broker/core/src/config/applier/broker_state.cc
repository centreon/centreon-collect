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

#include "com/centreon/broker/config/applier/broker_state.hh"

#include <cassert>

#include "broker/core/bbdo/broker_stream.hh"
#include "common/log_v2/log_v2.hh"

using com::centreon::common::log_v2::log_v2;

namespace com::centreon::broker::config::applier {

/**
 * @brief Default constructor.
 */
broker_state::broker_state()
    : state(common::BROKER, log_v2::instance().get(log_v2::CONFIG)) {}

/**
 * @brief Get the state of cbd. It must not be called from cbmod.
 *
 * @return The instance loaded with state::load().
 */
broker_state& broker_state::instance() {
  state& st = state::instance();
  assert(st.peer_type() == common::BROKER);
  return static_cast<broker_state&>(st);
}

/**
 * @brief Create a BBDO stream for cbd.
 *
 * @param is_input true if we receive bbdo events such as broker input
 * @param grpc_serialized true if serialization is done by grpc stream only
 * @param extensions The extensions the stream can negotiate.
 *
 * @return The new stream.
 */
std::unique_ptr<bbdo::stream> broker_state::new_bbdo_stream(
    bool is_input,
    bool grpc_serialized,
    const std::list<std::shared_ptr<io::extension>>& extensions) {
  return std::make_unique<bbdo::broker_stream>(*this, is_input, grpc_serialized,
                                               extensions);
}

/**
 * @brief Set the directories of the pollers configurations.
 *
 * @param s The configuration to apply.
 * @param cache_dir The cache directory of Broker.
 */
void broker_state::_apply_config_dirs(const config::state& s,
                                      const std::filesystem::path& cache_dir) {
  // Configuration cache directory (from php).
  set_config_cache_dir(s.config_cache_dir());

  // Pollers configuration directory.
  // If not provided in the configuration, use a default directory.
  if (!s.config_cache_dir().empty() && s.pollers_config_dir().empty())
    set_pollers_config_dir(cache_dir / "pollers-configuration/");
  else
    set_pollers_config_dir(s.pollers_config_dir());
}

/**
 * @brief Get the configuration cache directory used by php to write
 * pollers' configurations.
 *
 * @return The configuration cache directory.
 */
const std::filesystem::path& broker_state::config_cache_dir() const noexcept {
  return _config_cache_dir;
}

/**
 * @brief Set the configuration cache directory.
 *
 * @param config_cache_dir The configuration cache directory.
 */
void broker_state::set_config_cache_dir(
    const std::filesystem::path& config_cache_dir) {
  _config_cache_dir = config_cache_dir;
}

/**
 * @brief Get the pollers configurations directory.
 *
 * @return The pollers configurations directory.
 */
const std::filesystem::path& broker_state::pollers_config_dir() const noexcept {
  return _pollers_config_dir;
}

/**
 * @brief Set the pollers configurations directory.
 *
 * @param pollers_config_dir The pollers configurations directory.
 */
void broker_state::set_pollers_config_dir(
    const std::filesystem::path& pollers_config_dir) {
  _pollers_config_dir = pollers_config_dir;
}

/**
 * @brief The peer with the given poller_id has its engine configuration version
 * set to the given one.
 *
 * @param poller_id Poller ID concerned by the modification.
 * @param version The version to set.
 */
void broker_state::set_engine_configuration(uint64_t poller_id,
                                            const std::string& version) {
  absl::MutexLock lck(_connected_peers_m);
  _engine_configuration[poller_id] = version;
}

/**
 * @brief Get the engine configuration for a poller. On error an empty string is
 * returned.
 *
 * @param poller_id The poller id.
 *
 * @return The engine configuration as a string.
 */
std::string broker_state::engine_configuration(uint64_t poller_id) const {
  absl::MutexLock lck(_connected_peers_m);
  auto found = _engine_configuration.find(poller_id);
  if (found != _engine_configuration.end())
    return found->second;
  else
    return "";
}

}  // namespace com::centreon::broker::config::applier
