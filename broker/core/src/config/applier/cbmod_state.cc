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

#include "com/centreon/broker/config/applier/cbmod_state.hh"

#include "broker/core/bbdo/cbmod_stream.hh"
#include "common/log_v2/log_v2.hh"

using com::centreon::common::log_v2::log_v2;

namespace com::centreon::broker::config::applier {

/**
 * @brief Default constructor.
 */
cbmod_state::cbmod_state()
    : state(common::ENGINE, log_v2::instance().get(log_v2::CONFIG)) {}

/**
 * @brief Create a BBDO stream for cbmod.
 *
 * @param is_input true if we receive bbdo events such as broker input
 * @param grpc_serialized true if serialization is done by grpc stream only
 * @param extensions The extensions the stream can negotiate.
 *
 * @return The new stream.
 */
std::unique_ptr<bbdo::stream> cbmod_state::new_bbdo_stream(
    bool is_input,
    bool grpc_serialized,
    const std::list<std::shared_ptr<io::extension>>& extensions) {
  return std::make_unique<bbdo::cbmod_stream>(*this, is_input, grpc_serialized,
                                              extensions);
}

/**
 * @brief Set the Engine configuration directory.
 *
 * @param s The configuration to apply.
 * @param cache_dir The cache directory of Broker, not used by cbmod.
 */
void cbmod_state::_apply_config_dirs(const config::state& s,
                                     const std::filesystem::path& cache_dir
                                     [[maybe_unused]]) {
  if (!s.engine_config_dir().empty())
    set_engine_config_dir(s.engine_config_dir());
}

/**
 * @brief Get the Engine configuration directory.
 *
 * @return The Engine configuration directory.
 */
const std::filesystem::path& cbmod_state::engine_config_dir() const noexcept {
  return _engine_config_dir;
}

/**
 * @brief Set the Engine configuration directory.
 *
 * @param dir The Engine configuration directory.
 */
void cbmod_state::set_engine_config_dir(const std::filesystem::path& dir) {
  _engine_config_dir = dir;
}

/**
 * @brief Specify if a broker needs an update. And then set the broker as ready
 * to receive data.
 *
 * @param poller_id The poller id.
 * @param poller_name The poller name.
 * @param broker_name The broker name.
 * @param peer_type The peer type.
 * @param need_update true if the broker needs an update, false otherwise.
 */
void cbmod_state::set_broker_needs_update(uint64_t poller_id,
                                          const std::string& poller_name,
                                          const std::string& broker_name,
                                          common::PeerType peer_type,
                                          bool need_update) {
  absl::MutexLock lck(_connected_peers_m);
  auto found = _connected_peers.find({poller_id, poller_name, broker_name});
  if (found != _connected_peers.end()) {
    found->second.needs_update = need_update;
    found->second.ready = true;
  } else {
    auto logger = log_v2::instance().get(log_v2::CORE);
    SPDLOG_LOGGER_WARN(
        logger,
        "Poller '{}' with id {} and type '{}' not found in connected peers",
        broker_name, poller_id,
        common::PeerType_descriptor()->FindValueByNumber(peer_type)->name());
  }
}

/**
 * @brief Set all the connected peers as ready to receive data (no extended
 * negotiation available).
 */
void cbmod_state::set_peers_ready() {
  absl::MutexLock lck(_connected_peers_m);
  for (auto& p : _connected_peers)
    p.second.ready = true;
}

/**
 * @brief Check if a broker needs an update.
 *
 * @param poller_id The poller id.
 * @param poller_name The poller name.
 * @param broker_name The broker name.
 *
 * @return true if the broker needs an update, false otherwise.
 */
bool cbmod_state::broker_needs_update(uint64_t poller_id,
                                      const std::string& poller_name,
                                      const std::string& broker_name) const {
  auto found = _connected_peers.find({poller_id, poller_name, broker_name});
  if (found != _connected_peers.end())
    return found->second.needs_update;
  else
    return false;
}

/**
 * @brief Wait for 20 seconds for all Brokers to be ready and then check if at
 * least one broker needs an update.
 *
 * @return true if at least one broker needs an update, false otherwise.
 */
bool cbmod_state::broker_needs_update() const {
  auto brokers_ready = [this] {
    for (auto& p : _connected_peers) {
      if (p.second.peer_type == common::BROKER && !p.second.ready)
        return false;
    }
    return true;
  };

  absl::MutexLock lck(_connected_peers_m);
  // Let's wait for at most 20 seconds for all brokers to be ready.
  _connected_peers_m.AwaitWithTimeout(absl::Condition(&brokers_ready),
                                      absl::Seconds(20));

  // Now, we can check if they need some updates.
  for (auto& p : _connected_peers) {
    if (p.second.peer_type == common::BROKER && p.second.needs_update)
      return true;
  }
  return false;
}

}  // namespace com::centreon::broker::config::applier
