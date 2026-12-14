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

TEST(stats_exporter_endpoints_test, connector_counters) {
  std::vector<nlohmann::json> stats{{{"name", "central-rrd"},
                                     {"state", "connected"},
                                     {"created_at", 1000.0},
                                     {"events_read", 0},
                                     {"events_written", 4000},
                                     {"errors", 2}}};
  auto e = endpoints_from_stats(stats);
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].events.since, 1000);
  EXPECT_EQ(e[0].events.read, 0u);
  EXPECT_EQ(e[0].events.written, 4000u);
  EXPECT_EQ(e[0].events.errors, 2u);
}

TEST(stats_exporter_endpoints_test, acceptor_clients_and_their_counters) {
  std::vector<nlohmann::json> stats{{{"name", "central-broker-master-input"},
                                     {"state", "listening"},
                                     {"central-broker-master-input-1",
                                      {{"state", "connected"},
                                       {"created_at", 2000.0},
                                       {"last_event_at", 2100.0},
                                       {"event_processing_speed", 4.0},
                                       {"events_read", 1200},
                                       {"events_written", 3},
                                       {"errors", 0}}},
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
  const client_view& first = e[0].clients[0];
  EXPECT_EQ(first.name, "central-broker-master-input-1");
  EXPECT_TRUE(first.connected);
  EXPECT_EQ(first.events.since, 2000);
  EXPECT_EQ(first.events.read, 1200u);
  EXPECT_EQ(first.events.written, 3u);
  EXPECT_EQ(e[0].clients[1].events.read, 7u);
}
