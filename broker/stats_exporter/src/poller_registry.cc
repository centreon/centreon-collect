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

#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/persistent_cache.hh"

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
 * @param cache where pollers are saved, may be null
 * @param logger
 */
poller_registry::poller_registry(time_t start,
                                 std::shared_ptr<persistent_cache> cache,
                                 const std::shared_ptr<spdlog::logger>& logger)
    : _start(start), _cache(std::move(cache)), _logger(logger) {}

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
 * @return true if the poller started or stopped: Engine sends this event once,
 * so the caller saves the registry before it is acknowledged
 */
bool poller_registry::on_instance(const Instance& instance, time_t now) {
  if (!instance.instance_id())
    return false;
  absl::MutexLock l(_protect);
  poller_record& p = _poller(instance.instance_id());
  if (!instance.name().empty())
    p.name = instance.name();
  if (!instance.version().empty())
    p.version = instance.version();
  const bool changed = p.running != instance.running();
  p.running = instance.running();
  if (!p.running)
    p.last_stop = now;
  p.last_seen = now;
  _modified = true;
  return changed;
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
  p.last_seen = now;
  _modified = true;
}

/**
 * @brief Compare the peers connected now with the peers known as connected.
 *
 * A known peer that is gone, or whose connection date changed (it
 * reconnected between two calls), counts one disconnection. A peer with a
 * poller id makes its poller known.
 *
 * @param peers peers connected now
 * @param now Broker time
 */
void poller_registry::observe_peers(const std::vector<peer_view>& peers,
                                    time_t now) {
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
      p.last_seen = now;
    }
  }
}

/**
 * @brief The pollers and peers with the health of each poller, after
 * forgetting the pollers not heard of for forget_after seconds.
 *
 * @param now Broker time
 * @param stale_after seconds without heartbeat after which a poller is stale
 * @param forget_after seconds without news after which a poller without
 * connected peer is forgotten, 0 for never
 * @return the snapshot
 */
registry_snapshot poller_registry::snapshot(time_t now,
                                            uint32_t stale_after,
                                            uint32_t forget_after) {
  absl::MutexLock l(_protect);

  absl::flat_hash_set<uint64_t> connected, direct;
  for (const auto& [key, peer] : _peers) {
    direct.insert(peer.poller_id);
    if (peer.connected)
      connected.insert(peer.poller_id);
  }

  if (forget_after) {
    absl::flat_hash_set<uint64_t> forgotten;
    absl::erase_if(_pollers, [&](const auto& entry) {
      const poller_record& p = entry.second;
      const time_t last_news = std::max(p.last_seen, p.last_heartbeat);
      if (connected.contains(p.id) ||
          now - last_news <= static_cast<time_t>(forget_after))
        return false;
      SPDLOG_LOGGER_INFO(_logger,
                         "stats_exporter: poller {} ('{}') forgotten, "
                         "nothing received from it for {} s",
                         p.id, p.name, now - last_news);
      forgotten.insert(p.id);
      return true;
    });
    if (!forgotten.empty()) {
      absl::erase_if(_peers, [&forgotten](const auto& entry) {
        return forgotten.contains(std::get<0>(entry.first));
      });
      _modified = true;
    }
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

  retval.peers.reserve(_peers.size());
  for (const auto& [key, peer] : _peers)
    retval.peers.push_back(peer);
  std::sort(retval.peers.begin(), retval.peers.end(),
            [](const peer_record& a, const peer_record& b) {
              return std::tie(a.poller_id, a.poller_name, a.broker_name) <
                     std::tie(b.poller_id, b.poller_name, b.broker_name);
            });
  return retval;
}

/**
 * @brief Number of pollers known.
 */
size_t poller_registry::size() const {
  absl::MutexLock l(_protect);
  return _pollers.size();
}

/**
 * @brief Read the pollers saved in the cache: an Instance event (name,
 * version, running, end_time as the last stop) and an InstanceStatus event
 * (last_alive as the last heartbeat, last_command_check as the last news) per
 * poller. Other events are ignored.
 * The loaded pollers are not considered as changes.
 *
 * @return number of pollers read
 */
size_t poller_registry::load() {
  if (!_cache)
    return 0;
  std::shared_ptr<io::data> d;
  absl::MutexLock l(_protect);
  for (_cache->get(d); d; _cache->get(d)) {
    if (d->type() == neb::pb_instance::static_type()) {
      const Instance& i = std::static_pointer_cast<neb::pb_instance>(d)->obj();
      if (!i.instance_id())
        continue;
      poller_record& p = _poller(i.instance_id());
      p.name = i.name();
      p.version = i.version();
      p.running = i.running();
      p.last_stop = i.end_time();
    } else if (d->type() == neb::pb_instance_status::static_type()) {
      const InstanceStatus& s =
          std::static_pointer_cast<neb::pb_instance_status>(d)->obj();
      if (!s.instance_id())
        continue;
      poller_record& p = _poller(s.instance_id());
      p.last_heartbeat = s.last_alive();
      p.last_seen = s.last_command_check();
    }
  }
  _modified = false;
  return _pollers.size();
}

/**
 * @brief Replace the content of the cache by the pollers, if one changed
 * since the last save and that save is at least min_interval old. The fields
 * used are listed in load().
 *
 * @param min_interval
 * @return true if the cache was written
 */
bool poller_registry::save(std::chrono::seconds min_interval) {
  const auto now = std::chrono::steady_clock::now();
  absl::MutexLock l(_protect);
  if (!_cache || !_modified || now < _last_save + min_interval)
    return false;
  /* a failing cache is retried after min_interval, not on each call */
  _last_save = now;
  _cache->transaction();
  for (const auto& [id, p] : _pollers) {
    auto instance = std::make_shared<neb::pb_instance>();
    Instance& i = instance->mut_obj();
    i.set_instance_id(id);
    i.set_name(p.name);
    i.set_version(p.version);
    i.set_running(p.running);
    i.set_end_time(p.last_stop);
    _cache->add(instance);

    auto status = std::make_shared<neb::pb_instance_status>();
    InstanceStatus& s = status->mut_obj();
    s.set_instance_id(id);
    s.set_last_alive(p.last_heartbeat);
    s.set_last_command_check(p.last_seen);
    _cache->add(status);
  }
  _cache->commit();
  _modified = false;
  return true;
}
