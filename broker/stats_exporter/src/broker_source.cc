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

#include "com/centreon/broker/stats_exporter/broker_source.hh"

#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/stats/center.hh"
#include "com/centreon/broker/stats/helper.hh"
#include "com/centreon/common/pool.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;

/**
 * @brief The peers of the peer registry, with their type in lower case.
 */
std::vector<peer_view> live_source::peers() const {
  std::vector<peer_view> retval;
  for (const auto& p : config::applier::state::instance().connected_peers()) {
    peer_view& v = retval.emplace_back();
    v.poller_id = p.poller_id;
    v.poller_name = p.poller_name;
    v.broker_name = p.broker_name;
    v.type = absl::AsciiStrToLower(
        com::centreon::common::PeerType_Name(p.peer_type));
    v.connected_since = p.connected_since;
  }
  return retval;
}

/**
 * @brief Copies of the processing and SQL manager statistics; each getter of
 * stats::center takes its lock.
 */
void live_source::stats(ProcessingStats* processing,
                        SqlManagerStats* sql) const {
  auto center = config::applier::state::instance().center();
  center->get_processing_stats(processing);
  center->get_sql_manager_stats(sql);
}

/**
 * @brief The endpoints, from the statistics the stats module and the gRPC API
 * also read. Each lock is taken with a timeout, so a busy endpoint delays the
 * export by 100 ms at most instead of blocking it.
 */
std::vector<endpoint_view> live_source::endpoints() const {
  std::vector<nlohmann::json> stats;
  if (!stats::get_endpoint_stats(stats))
    return {};
  return endpoints_from_stats(stats);
}

size_t live_source::pool_size() const {
  return com::centreon::common::pool::instance().get_pool_size();
}

broker_identity live_source::identity() const {
  const auto& s = config::applier::state::instance();
  return {s.broker_name(), s.poller_id(), s.poller_name(),
          CENTREON_BROKER_VERSION};
}

namespace {

/**
 * @brief Value of an unsigned counter of a tree, if it is there.
 */
std::optional<uint64_t> get_counter(const nlohmann::json& tree,
                                    const char* key) {
  auto it = tree.find(key);
  if (it == tree.end() || !it->is_number())
    return std::nullopt;
  return it->get<uint64_t>();
}

/**
 * @brief The counters stat_visitable gives, counted since created_at.
 */
event_counters get_events(const nlohmann::json& tree) {
  event_counters retval;
  retval.since = static_cast<time_t>(tree.value("created_at", 0.0));
  retval.read = get_counter(tree, "events_read").value_or(0);
  retval.written = get_counter(tree, "events_written").value_or(0);
  retval.errors = get_counter(tree, "errors").value_or(0);
  return retval;
}

/**
 * @brief The client trees of an acceptor: objects with a state, except the
 * failover endpoint.
 */
bool is_client(const nlohmann::json::const_iterator& it) {
  return it.key() != "failover" && it->is_object() && it->contains("state");
}

}  // namespace

/**
 * @brief Health of each endpoint, read from the trees of
 * stats::get_endpoint_stats.
 *
 * A connector (failover) is connected when its state is "connected"; it gives
 * its counters, and the statistics of its stream (RRD, Lua). An acceptor is
 * "listening" and gives the tree of each client (feeder) under the client
 * name, with the peer the BBDO stream negotiated: it is connected when one of
 * them is.
 *
 * @param stats one tree per endpoint
 * @return the endpoints with a name
 */
std::vector<endpoint_view>
com::centreon::broker::stats_exporter::endpoints_from_stats(
    const std::vector<nlohmann::json>& stats) {
  std::vector<endpoint_view> retval;
  for (const nlohmann::json& tree : stats) {
    auto name = tree.find("name");
    if (name == tree.end() || !name->is_string())
      continue;
    endpoint_view& v = retval.emplace_back();
    v.name = name->get<std::string>();
    v.last_event = static_cast<time_t>(tree.value("last_event_at", 0.0));
    v.event_rate = tree.value("event_processing_speed", 0.0);
    const std::string state = tree.value("state", std::string());
    if (state == "listening") {
      v.acceptor = true;
      for (auto it = tree.begin(); it != tree.end(); ++it) {
        if (!is_client(it))
          continue;
        client_view& c = v.clients.emplace_back();
        c.name = it->value("peer_broker_name", it.key());
        c.poller_id = get_counter(*it, "peer_poller_id").value_or(0);
        c.poller_name = it->value("peer_poller_name", std::string());
        c.type = it->value("peer_type", std::string());
        c.connected = it->value("state", std::string()) == "connected";
        c.events = get_events(*it);
        v.connected = v.connected || c.connected;
        v.last_event = std::max(
            v.last_event, static_cast<time_t>(it->value("last_event_at", 0.0)));
        v.event_rate += it->value("event_processing_speed", 0.0);
      }
    } else {
      v.connected = state == "connected";
      v.events = get_events(tree);
      v.stream_since =
          static_cast<time_t>(tree.value("last_connection_success", 0.0));
      v.rrd_updates = get_counter(tree, "rrd_updates");
      v.rrd_rebuilds_pending = get_counter(tree, "rrd_rebuilds_pending");
      v.lua_events = get_counter(tree, "lua_events");
      v.lua_errors = get_counter(tree, "lua_errors");
    }
  }
  return retval;
}
