/**
 * Copyright 2011-2012, 2021-2024 Centreon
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

#ifndef CCB_CONFIG_APPLIER_STATE_HH
#define CCB_CONFIG_APPLIER_STATE_HH

#include "com/centreon/broker/config/applier/modules.hh"
#include "com/centreon/broker/config/state.hh"
#include "com/centreon/broker/io/extension.hh"
#include "com/centreon/broker/stats/center.hh"
#include "common.pb.h"

namespace com::centreon::broker::bbdo {
class stream;
}

namespace com::centreon::broker::config::applier {
/**
 *  @class state state.hh "com/centreon/broker/config/applier/state.hh"
 *  @brief Apply a configuration.
 *
 *  Apply some configuration state. This class contains what cbd and cbmod have
 *  in common, the rest is in broker_state and cbmod_state.
 */
class state {
 public:
  struct stats {
    uint32_t sql_slowest_statements_count = false;
    uint32_t sql_slowest_queries_count = false;
  };

  struct peer {
    uint64_t poller_id;
    std::string poller_name;
    std::string broker_name;
    time_t connected_since;
    /* Is it a broker, an engine, a map or an unknown peer? */
    common::PeerType peer_type;
    /* Does the peer support extended negotiation? */
    bool extended_negotiation;
    /* Does this peer need an update concerning the engine configuration? */
    bool needs_update;
    /* Is this peer ready to receive data? That's to say negociation and engine
     * configuration exchanged. */
    bool ready = false;
  };

 private:
  const common::PeerType _peer_type;
  std::string _cache_dir;
  uint64_t _poller_id;
  uint64_t _original_poller_id;
  uint32_t _rpc_port;
  bbdo::bbdo_version _bbdo_version;
  std::string _poller_name;
  std::string _broker_name;
  size_t _pool_size;

  modules _modules;

  std::shared_ptr<com::centreon::broker::stats::center> _center;

  static stats _stats_conf;

 protected:
  /* This map is indexed by the tuple {poller_id, poller_name, broker_name}. */
  absl::flat_hash_map<std::tuple<uint64_t, std::string, std::string>, peer>
      _connected_peers ABSL_GUARDED_BY(_connected_peers_m);
  mutable absl::Mutex _connected_peers_m;

  state(common::PeerType peer_type,
        const std::shared_ptr<spdlog::logger>& logger);

  /**
   * @brief Set the configuration directories specific to cbd or to cbmod. It is
   * called by apply() with BBDO 3, before modules and endpoints are applied.
   *
   * @param s The configuration to apply.
   * @param cache_dir The cache directory of Broker.
   */
  virtual void _apply_config_dirs(const config::state& s,
                                  const std::filesystem::path& cache_dir) = 0;

 public:
  static state& instance();
  static void load(std::unique_ptr<state> st);
  static void unload();
  static bool loaded();

  virtual ~state() noexcept = default;
  state(const state&) = delete;
  state& operator=(const state&) = delete;
  void apply(const config::state& s, bool run_mux = true);
  const std::string& cache_dir() const noexcept;
  uint32_t rpc_port() const noexcept;
  bbdo::bbdo_version get_bbdo_version() const noexcept;
  uint64_t poller_id() const noexcept;
  /**
   * @brief Poller ID from the 'poller_id' configuration key, even when a
   * 'uid' overrides it in poller_id() (see config::state::original_poller_id).
   */
  uint64_t original_poller_id() const { return _original_poller_id; }
  size_t pool_size() const noexcept;
  const std::string& broker_name() const noexcept;
  const std::string& poller_name() const noexcept;
  modules& get_modules();
  void add_peer(uint64_t poller_id,
                const std::string& poller_name,
                const std::string& broker_name,
                common::PeerType peer_type,
                bool extended_negotiation)
      ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  void remove_peer(uint64_t poller_id,
                   const std::string& poller_name,
                   const std::string& broker_name)
      ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  bool has_connection_from_poller(uint64_t poller_id) const
      ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  static stats& mut_stats_conf();
  static const stats& stats_conf();
  std::vector<peer> connected_peers() const
      ABSL_LOCKS_EXCLUDED(_connected_peers_m);
  common::PeerType peer_type() const;
  std::shared_ptr<com::centreon::broker::stats::center> center() const;

  /**
   * @brief Create the BBDO stream of cbd or the one of cbmod.
   *
   * @param is_input true if we receive bbdo events such as broker input
   * @param grpc_serialized true if serialization is done by grpc stream only
   * @param extensions The extensions the stream can negotiate.
   *
   * @return The new stream.
   */
  virtual std::unique_ptr<bbdo::stream> new_bbdo_stream(
      bool is_input,
      bool grpc_serialized,
      const std::list<std::shared_ptr<io::extension>>& extensions) = 0;
};
}  // namespace com::centreon::broker::config::applier

#endif  // !CCB_CONFIG_APPLIER_STATE_HH
