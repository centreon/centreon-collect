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

#include <gtest/gtest.h>

using namespace com::centreon::broker::stats_exporter;

/* The trees below have the shape stats::get_endpoint_stats gives:
 * stat_visitable::stats, then the forwarded statistics of the endpoint. */

TEST(stats_exporter_endpoints_test, connector_is_connected_by_its_state) {
  std::vector<nlohmann::json> stats{{{"name", "central-rrd"},
                                     {"state", "connected"},
                                     {"last_event_at", 1700000000.0},
                                     {"event_processing_speed", 12.5},
                                     {"failover", nlohmann::json::object()}},
                                    {{"name", "central-sql"},
                                     {"state", "connecting"},
                                     {"last_event_at", 0.0},
                                     {"event_processing_speed", 0.0}}};
  auto e = endpoints_from_stats(stats);
  ASSERT_EQ(e.size(), 2u);
  EXPECT_EQ(e[0].name, "central-rrd");
  EXPECT_TRUE(e[0].connected);
  EXPECT_EQ(e[0].last_event, 1700000000);
  EXPECT_DOUBLE_EQ(e[0].event_rate, 12.5);
  EXPECT_FALSE(e[1].connected);
  EXPECT_EQ(e[1].last_event, 0);
}

TEST(stats_exporter_endpoints_test, acceptor_is_connected_by_its_clients) {
  std::vector<nlohmann::json> stats{
      {{"name", "central-map"},
       {"state", "listening"},
       {"central-map-1", {{"state", "disconnected"}}},
       {"central-map-2", {{"state", "connected"}}}},
      {{"name", "central-broker-input"},
       {"state", "listening"},
       {"central-broker-input-1", {{"state", "disconnected"}}}},
      {{"name", "secondary"},
       {"state", "listening"},
       {"failover", {{"state", "connected"}}}}};
  auto e = endpoints_from_stats(stats);
  ASSERT_EQ(e.size(), 3u);
  EXPECT_TRUE(e[0].connected) << "one client connected";
  EXPECT_FALSE(e[1].connected) << "no client connected";
  EXPECT_FALSE(e[2].connected) << "the failover is another endpoint";
}

TEST(stats_exporter_endpoints_test, tree_without_name_is_ignored) {
  std::vector<nlohmann::json> stats{{{"state", "connected"}}};
  EXPECT_TRUE(endpoints_from_stats(stats).empty());
}

TEST(stats_exporter_endpoints_test, connector_counters_and_module_stats) {
  std::vector<nlohmann::json> stats{{{"name", "central-rrd"},
                                     {"state", "connected"},
                                     {"created_at", 1000.0},
                                     {"last_connection_success", 1100.0},
                                     {"events_read", 0},
                                     {"events_written", 4000},
                                     {"errors", 2},
                                     {"rrd_updates", 3900},
                                     {"rrd_rebuilds_pending", 1}},
                                    {{"name", "notifications"},
                                     {"state", "connected"},
                                     {"lua_events", 90},
                                     {"lua_errors", 4}}};
  auto e = endpoints_from_stats(stats);
  ASSERT_EQ(e.size(), 2u);
  EXPECT_EQ(e[0].events.since, 1000);
  EXPECT_EQ(e[0].events.written, 4000u);
  EXPECT_EQ(e[0].events.errors, 2u);
  EXPECT_EQ(e[0].stream_since, 1100);
  EXPECT_EQ(e[0].rrd_updates, 3900u);
  EXPECT_EQ(e[0].rrd_rebuilds_pending, 1u);
  EXPECT_FALSE(e[0].lua_events.has_value());
  EXPECT_EQ(e[1].lua_events, 90u);
  EXPECT_EQ(e[1].lua_errors, 4u);
  EXPECT_FALSE(e[1].rrd_updates.has_value());
}

TEST(stats_exporter_endpoints_test, acceptor_clients_and_their_peer) {
  std::vector<nlohmann::json> stats{
      {{"name", "central-broker-master-input"},
       {"state", "listening"},
       {"central-broker-master-input-1",
        {{"state", "connected"},
         {"created_at", 2000.0},
         {"last_event_at", 2100.0},
         {"event_processing_speed", 4.0},
         {"events_read", 1200},
         {"events_written", 3},
         {"errors", 0},
         {"peer_poller_id", 2},
         {"peer_poller_name", "poller-2"},
         {"peer_broker_name", "central-module-master2"}}},
       {"central-broker-master-input-2",
        {{"state", "connected"},
         {"last_event_at", 2050.0},
         {"event_processing_speed", 1.0},
         {"events_read", 7}}}}};
  auto e = endpoints_from_stats(stats);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_TRUE(e[0].acceptor);
  EXPECT_EQ(e[0].last_event, 2100) << "the last event of its clients";
  EXPECT_DOUBLE_EQ(e[0].event_rate, 5.0) << "the sum of its clients";
  ASSERT_EQ(e[0].clients.size(), 2u);
  const client_view& poller = e[0].clients[0];
  EXPECT_EQ(poller.name, "central-module-master2");
  EXPECT_EQ(poller.poller_id, 2u);
  EXPECT_EQ(poller.poller_name, "poller-2");
  EXPECT_EQ(poller.events.since, 2000);
  EXPECT_EQ(poller.events.read, 1200u);
  const client_view& unknown = e[0].clients[1];
  EXPECT_EQ(unknown.name, "central-broker-master-input-2")
      << "no peer negotiated: the name of the connection";
  EXPECT_EQ(unknown.poller_id, 0u);
}
