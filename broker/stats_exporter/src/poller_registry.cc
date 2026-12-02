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

#include "com/centreon/broker/stats_exporter/poller_registry.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;

/**
 * @brief Name of a health state, as exported in the state attribute.
 *
 * @param health
 * @return "stopped", "disconnected", "stale" or "ok"
 */
std::string_view com::centreon::broker::stats_exporter::to_string(
    poller_health health) {
  switch (health) {
    case poller_health::stopped:
      return "stopped";
    case poller_health::disconnected:
      return "disconnected";
    case poller_health::stale:
      return "stale";
    case poller_health::ok:
      return "ok";
  }
  return "ok";
}

/**
 * @brief Construct an empty registry.
 *
 * @param start Broker time of the start: no poller is stale before
 * stale_after seconds after it
 * @param logger
 */
poller_registry::poller_registry(time_t start,
                                 const std::shared_ptr<spdlog::logger>& logger)
    : _start(start), _logger(logger) {}

/**
 * @brief The record of a poller, created if needed.
 *
 * @param id poller id (instance id)
 * @return the record
 */
poller_record& poller_registry::_poller(uint64_t id) {
  auto& p = _pollers[id];
  p.id = id;
  return p;
}

/**
 * @brief Count the end of a connection of a peer, graceful if its poller
 * announced its stop after this connection was opened.
 *
 * @param peer a connected peer, marked disconnected
 */
void poller_registry::_disconnected(peer_record& peer) {
  peer.connected = false;
  auto found = _pollers.find(peer.poller_id);
  if (found != _pollers.end() && found->second.last_stop &&
      found->second.last_stop >= peer.connected_since) {
    ++peer.graceful;
    SPDLOG_LOGGER_INFO(_logger,
                       "stats_exporter: peer '{}' of poller {} ('{}') "
                       "disconnected after its stop",
                       peer.broker_name, peer.poller_id, peer.poller_name);
  } else {
    ++peer.abnormal;
    SPDLOG_LOGGER_WARN(_logger,
                       "stats_exporter: peer '{}' of poller {} ('{}') "
                       "disconnected without announcing a stop",
                       peer.broker_name, peer.poller_id, peer.poller_name);
  }
}

/**
 * @brief Store what an Instance event says of its poller: name, version and
 * whether Engine is running.
 *
 * @param instance
 * @param now Broker time of the reception
 */
void poller_registry::on_instance(const Instance& instance, time_t now) {
  if (!instance.instance_id())
    return;
  absl::MutexLock l(_protect);
  poller_record& p = _poller(instance.instance_id());
  if (!instance.name().empty())
    p.name = instance.name();
  if (!instance.version().empty())
    p.version = instance.version();
  p.running = instance.running();
  if (!p.running)
    p.last_stop = now;
}

/**
 * @brief Store the reception of a heartbeat of a poller.
 *
 * @param status
 * @param now Broker time of the reception
 */
void poller_registry::on_instance_status(const InstanceStatus& status,
                                         time_t now) {
  if (!status.instance_id())
    return;
  absl::MutexLock l(_protect);
  poller_record& p = _poller(status.instance_id());
  p.last_heartbeat = now;
}

/**
 * @brief Compare the peers connected now with the peers known as connected.
 *
 * A known peer that is gone, or whose connection date changed (it
 * reconnected between two calls), counts one disconnection. A peer with a
 * poller id makes its poller known.
 *
 * @param peers peers connected now
 */
void poller_registry::observe_peers(const std::vector<peer_view>& peers) {
  absl::MutexLock l(_protect);

  absl::flat_hash_map<peer_key, const peer_view*> current;
  for (const auto& p : peers)
    current.emplace(peer_key{p.poller_id, p.poller_name, p.broker_name}, &p);

  for (auto& [key, record] : _peers) {
    if (!record.connected)
      continue;
    auto found = current.find(key);
    if (found == current.end() ||
        found->second->connected_since != record.connected_since)
      _disconnected(record);
  }

  for (const auto& [key, view] : current) {
    peer_record& record = _peers[key];
    static_cast<peer_view&>(record) = *view;
    record.connected = true;
    if (view->poller_id) {
      poller_record& p = _poller(view->poller_id);
      if (p.name.empty())
        p.name = view->poller_name;
    }
  }
}

/**
 * @brief The pollers and peers with the health of each poller.
 *
 * @param now Broker time
 * @param stale_after seconds without heartbeat after which a poller is stale
 * @return the snapshot
 */
registry_snapshot poller_registry::snapshot(time_t now, uint32_t stale_after) {
  absl::MutexLock l(_protect);

  absl::flat_hash_set<uint64_t> connected, direct;
  for (const auto& [key, peer] : _peers) {
    direct.insert(peer.poller_id);
    if (peer.connected)
      connected.insert(peer.poller_id);
  }

  registry_snapshot retval;
  retval.pollers.reserve(_pollers.size());
  for (const auto& [id, p] : _pollers) {
    poller_record& r = retval.pollers.emplace_back(p);
    if (!p.running)
      r.health = poller_health::stopped;
    else if (direct.contains(id) && !connected.contains(id))
      r.health = poller_health::disconnected;
    else if (now - std::max(p.last_heartbeat, _start) >
             static_cast<time_t>(stale_after))
      r.health = poller_health::stale;
    else
      r.health = poller_health::ok;
  }
  std::sort(retval.pollers.begin(), retval.pollers.end(),
            [](const poller_record& a, const poller_record& b) {
              return a.id < b.id;
            });

  /* The keys of _peers are unique, so sorting the keys orders the peers. */
  std::vector<const std::pair<const peer_key, peer_record>*> peers;
  peers.reserve(_peers.size());
  for (const auto& entry : _peers)
    peers.push_back(&entry);
  std::sort(peers.begin(), peers.end(),
            [](const auto* a, const auto* b) { return a->first < b->first; });
  retval.peers.reserve(peers.size());
  for (const auto* entry : peers)
    retval.peers.push_back(entry->second);
  return retval;
}

/**
 * @brief Number of pollers known.
 */
size_t poller_registry::size() const {
  absl::MutexLock l(_protect);
  return _pollers.size();
}
