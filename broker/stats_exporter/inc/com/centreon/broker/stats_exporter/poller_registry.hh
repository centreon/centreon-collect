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

#ifndef CCB_STATS_EXPORTER_POLLER_REGISTRY_HH
#define CCB_STATS_EXPORTER_POLLER_REGISTRY_HH

#include "bbdo/neb.pb.h"

namespace com::centreon::broker {
class persistent_cache;
}

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Health of a poller, from the worst to the best: a poller is in the
 * first state whose condition holds.
 */
enum class poller_health {
  /* Its last Instance event said running = false. */
  stopped,
  /* It had a direct BBDO connection to this Broker, none is left. */
  disconnected,
  /* No heartbeat (InstanceStatus) received for stale_after seconds. */
  stale,
  ok,
};

std::string_view to_string(poller_health health);

/**
 * @brief A BBDO peer as the peer registry of config::applier::state shows it.
 */
struct peer_view {
  uint64_t poller_id = 0;
  std::string poller_name;
  std::string broker_name;
  /* "engine", "broker", "map" or "unknown" */
  std::string type;
  time_t connected_since = 0;
};

/**
 * @brief A peer seen since this Broker started, connected or not, with its
 * disconnections.
 */
struct peer_record : peer_view {
  bool connected = false;
  /* Disconnections after the poller announced its stop. */
  uint64_t graceful = 0;
  /* Disconnections without a stop announced first: crash, kill, network. */
  uint64_t abnormal = 0;
};

/**
 * @brief What this Broker knows of a poller.
 */
struct poller_record {
  uint64_t id = 0;
  std::string name;
  /* Engine version, empty until an Instance event gives it. */
  std::string version;
  /* Unknown until an Instance event: a poller seen only through its
   * heartbeats or its connection is taken as running. */
  bool running = true;
  /* Broker time of the last InstanceStatus received. Broker time, not the
   * poller's last_alive, so that a clock skew does not hide a silence. */
  time_t last_heartbeat = 0;
  /* Broker time of the last Instance event with running = false. */
  time_t last_stop = 0;
  /* Broker time of the last event of the poller or of its connection. */
  time_t last_seen = 0;
  /* Set by poller_registry::snapshot. */
  poller_health health = poller_health::ok;
};

struct registry_snapshot {
  /* Sorted by poller id. */
  std::vector<poller_record> pollers;
  /* Sorted by poller id, poller name, broker name. */
  std::vector<peer_record> peers;
};

/**
 * @brief Health of the pollers seen by this Broker, built from the Instance
 * and InstanceStatus events and from the peer registry.
 *
 * The peer registry forgets a poller as soon as it disconnects, so the
 * registry keeps every peer seen since start, and every poller in the
 * persistent cache of the endpoint, so that a poller still down after a
 * restart of cbd is still exported. Shared by the streams of the endpoint;
 * every member is thread safe.
 */
class poller_registry {
  using peer_key = std::tuple<uint64_t, std::string, std::string>;

  mutable absl::Mutex _protect;
  absl::flat_hash_map<uint64_t, poller_record> _pollers
      ABSL_GUARDED_BY(_protect);
  absl::flat_hash_map<peer_key, peer_record> _peers ABSL_GUARDED_BY(_protect);
  /* Pollers changed since the last save. */
  bool _modified ABSL_GUARDED_BY(_protect) = false;
  std::chrono::steady_clock::time_point _last_save ABSL_GUARDED_BY(_protect) =
      std::chrono::steady_clock::time_point::min();

  /* Broker time when the registry was created: no poller is stale before
   * stale_after seconds after it. */
  const time_t _start;
  const std::shared_ptr<persistent_cache> _cache;
  const std::shared_ptr<spdlog::logger> _logger;

  poller_record& _poller(uint64_t id) ABSL_EXCLUSIVE_LOCKS_REQUIRED(_protect);
  void _disconnected(peer_record& peer) ABSL_EXCLUSIVE_LOCKS_REQUIRED(_protect);

 public:
  using pointer = std::shared_ptr<poller_registry>;

  poller_registry(time_t start,
                  std::shared_ptr<persistent_cache> cache,
                  const std::shared_ptr<spdlog::logger>& logger);

  void on_instance(const Instance& instance, time_t now)
      ABSL_LOCKS_EXCLUDED(_protect);
  void on_instance_status(const InstanceStatus& status, time_t now)
      ABSL_LOCKS_EXCLUDED(_protect);
  void observe_peers(const std::vector<peer_view>& peers, time_t now)
      ABSL_LOCKS_EXCLUDED(_protect);
  registry_snapshot snapshot(time_t now,
                             uint32_t stale_after,
                             uint32_t forget_after)
      ABSL_LOCKS_EXCLUDED(_protect);

  size_t size() const ABSL_LOCKS_EXCLUDED(_protect);
  size_t load() ABSL_LOCKS_EXCLUDED(_protect);
  bool save(std::chrono::seconds min_interval = std::chrono::seconds(0))
      ABSL_LOCKS_EXCLUDED(_protect);
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_POLLER_REGISTRY_HH
