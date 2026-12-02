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

#include <gtest/gtest.h>

#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace {

constexpr time_t k_start = 1'000'000;
constexpr uint32_t k_stale = 90;

Instance instance(uint64_t id, bool running, const std::string& version = "") {
  Instance i;
  i.set_instance_id(id);
  i.set_name("poller-" + std::to_string(id));
  i.set_running(running);
  i.set_version(version);
  return i;
}

InstanceStatus heartbeat(uint64_t id) {
  InstanceStatus s;
  s.set_instance_id(id);
  return s;
}

peer_view engine_peer(uint64_t id, time_t since) {
  return {id, "poller-" + std::to_string(id), "module" + std::to_string(id),
          "engine", since};
}

const poller_record& poller(const registry_snapshot& s, uint64_t id) {
  for (const auto& p : s.pollers)
    if (p.id == id)
      return p;
  throw std::runtime_error("poller not in snapshot");
}

class stats_exporter_registry_test : public ::testing::Test {
 protected:
  poller_registry registry{k_start, log_v2::instance().get(log_v2::STATS)};
};

}  // namespace

TEST_F(stats_exporter_registry_test, instance_gives_name_version_running) {
  registry.on_instance(instance(3, true, "26.10.0"), k_start + 1);
  auto s = registry.snapshot(k_start + 2, k_stale);
  ASSERT_EQ(s.pollers.size(), 1u);
  EXPECT_EQ(poller(s, 3).name, "poller-3");
  EXPECT_EQ(poller(s, 3).version, "26.10.0");
  EXPECT_TRUE(poller(s, 3).running);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);
}

TEST_F(stats_exporter_registry_test, no_heartbeat_is_stale_after_grace) {
  registry.on_instance(instance(3, true), k_start);
  EXPECT_EQ(poller(registry.snapshot(k_start + k_stale, k_stale), 3).health,
            poller_health::ok)
      << "no poller is stale before stale_after seconds after the start";
  EXPECT_EQ(poller(registry.snapshot(k_start + k_stale + 1, k_stale), 3).health,
            poller_health::stale);
}

TEST_F(stats_exporter_registry_test, heartbeat_keeps_the_poller_ok) {
  registry.on_instance_status(heartbeat(3), k_start + 100);
  auto s = registry.snapshot(k_start + 150, k_stale);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);
  EXPECT_EQ(poller(s, 3).last_heartbeat, k_start + 100);
  EXPECT_EQ(poller(registry.snapshot(k_start + 191, k_stale), 3).health,
            poller_health::stale);
}

TEST_F(stats_exporter_registry_test, stopped_poller_is_stopped) {
  registry.on_instance(instance(3, false), k_start + 1);
  auto s = registry.snapshot(k_start + 2, k_stale);
  EXPECT_FALSE(poller(s, 3).running);
  EXPECT_EQ(poller(s, 3).health, poller_health::stopped);
}

TEST_F(stats_exporter_registry_test, peer_gone_without_stop_is_abnormal) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)});
  auto s = registry.snapshot(k_start + 3, k_stale);
  ASSERT_EQ(s.peers.size(), 1u);
  EXPECT_TRUE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].type, "engine");

  registry.observe_peers({});
  s = registry.snapshot(k_start + 5, k_stale);
  ASSERT_EQ(s.peers.size(), 1u) << "a disconnected peer stays known";
  EXPECT_FALSE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
  EXPECT_EQ(s.peers[0].graceful, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::disconnected);
}

TEST_F(stats_exporter_registry_test, peer_gone_after_stop_is_graceful) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)});
  registry.on_instance(instance(3, false), k_start + 10);
  registry.observe_peers({});
  auto s = registry.snapshot(k_start + 12, k_stale);
  EXPECT_EQ(s.peers[0].graceful, 1u);
  EXPECT_EQ(s.peers[0].abnormal, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::stopped);
}

TEST_F(stats_exporter_registry_test, reconnection_between_observations) {
  registry.observe_peers({engine_peer(3, k_start + 1)});
  registry.observe_peers({engine_peer(3, k_start + 20)});
  auto s = registry.snapshot(k_start + 31, k_stale);
  ASSERT_EQ(s.peers.size(), 1u);
  EXPECT_TRUE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].connected_since, k_start + 20);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
}

TEST_F(stats_exporter_registry_test, restart_after_announced_stop) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)});
  registry.on_instance(instance(3, false), k_start + 10);
  registry.on_instance(instance(3, true), k_start + 15);
  registry.observe_peers({engine_peer(3, k_start + 15)});
  auto s = registry.snapshot(k_start + 21, k_stale);
  EXPECT_EQ(s.peers[0].graceful, 1u);
  EXPECT_EQ(s.peers[0].abnormal, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);

  /* The stop was before this connection: the next loss is abnormal. */
  registry.observe_peers({});
  s = registry.snapshot(k_start + 41, k_stale);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
}

TEST_F(stats_exporter_registry_test, peer_makes_its_poller_known) {
  registry.observe_peers({engine_peer(7, k_start)});
  auto s = registry.snapshot(k_start + 2, k_stale);
  ASSERT_EQ(s.pollers.size(), 1u);
  EXPECT_EQ(poller(s, 7).name, "poller-7");
  EXPECT_EQ(poller(s, 7).health, poller_health::ok);
}
