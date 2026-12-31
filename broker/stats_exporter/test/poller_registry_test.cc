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

#include "com/centreon/broker/file/disk_accessor.hh"
#include "com/centreon/broker/io/events.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/persistent_cache.hh"
#include "com/centreon/broker/stats_exporter/stream.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace {

constexpr time_t k_start = 1'000'000;
constexpr uint32_t k_stale = 90;
constexpr uint32_t k_forget = 3600;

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
  poller_registry registry{k_start, nullptr,
                           log_v2::instance().get(log_v2::STATS)};
};

}  // namespace

TEST_F(stats_exporter_registry_test, instance_gives_name_version_running) {
  registry.on_instance(instance(3, true, "26.10.0"), k_start + 1);
  auto s = registry.snapshot(k_start + 2, k_stale, k_forget);
  ASSERT_EQ(s.pollers.size(), 1u);
  EXPECT_EQ(poller(s, 3).name, "poller-3");
  EXPECT_EQ(poller(s, 3).version, "26.10.0");
  EXPECT_TRUE(poller(s, 3).running);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);
}

TEST_F(stats_exporter_registry_test, no_heartbeat_is_stale_after_grace) {
  registry.on_instance(instance(3, true), k_start);
  EXPECT_EQ(
      poller(registry.snapshot(k_start + k_stale, k_stale, k_forget), 3).health,
      poller_health::ok)
      << "no poller is stale before stale_after seconds after the start";
  EXPECT_EQ(
      poller(registry.snapshot(k_start + k_stale + 1, k_stale, k_forget), 3)
          .health,
      poller_health::stale);
}

TEST_F(stats_exporter_registry_test, heartbeat_keeps_the_poller_ok) {
  registry.on_instance_status(heartbeat(3), k_start + 100);
  auto s = registry.snapshot(k_start + 150, k_stale, k_forget);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);
  EXPECT_EQ(poller(s, 3).last_heartbeat, k_start + 100);
  EXPECT_EQ(
      poller(registry.snapshot(k_start + 191, k_stale, k_forget), 3).health,
      poller_health::stale);
}

TEST_F(stats_exporter_registry_test, stopped_poller_is_stopped) {
  registry.on_instance(instance(3, false), k_start + 1);
  auto s = registry.snapshot(k_start + 2, k_stale, k_forget);
  EXPECT_FALSE(poller(s, 3).running);
  EXPECT_EQ(poller(s, 3).health, poller_health::stopped);
}

TEST_F(stats_exporter_registry_test, peer_gone_without_stop_is_abnormal) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)}, k_start + 2);
  auto s = registry.snapshot(k_start + 3, k_stale, k_forget);
  ASSERT_EQ(s.peers.size(), 1u);
  EXPECT_TRUE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].type, "engine");

  registry.observe_peers({}, k_start + 4);
  s = registry.snapshot(k_start + 5, k_stale, k_forget);
  ASSERT_EQ(s.peers.size(), 1u) << "a disconnected peer stays known";
  EXPECT_FALSE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
  EXPECT_EQ(s.peers[0].graceful, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::disconnected);
}

TEST_F(stats_exporter_registry_test, peers_are_sorted_by_poller_then_names) {
  registry.observe_peers({{2, "b", "x", "engine", k_start},
                          {1, "b", "y", "engine", k_start},
                          {1, "b", "x", "broker", k_start},
                          {1, "a", "z", "engine", k_start}},
                         k_start + 1);
  const auto s = registry.snapshot(k_start + 2, k_stale, k_forget);
  std::vector<std::tuple<uint64_t, std::string, std::string>> order;
  for (const auto& p : s.peers)
    order.emplace_back(p.poller_id, p.poller_name, p.broker_name);
  const std::vector<std::tuple<uint64_t, std::string, std::string>> expected{
      {1, "a", "z"}, {1, "b", "x"}, {1, "b", "y"}, {2, "b", "x"}};
  EXPECT_EQ(order, expected);
}

TEST_F(stats_exporter_registry_test, peer_gone_after_stop_is_graceful) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)}, k_start + 2);
  registry.on_instance(instance(3, false), k_start + 10);
  registry.observe_peers({}, k_start + 11);
  auto s = registry.snapshot(k_start + 12, k_stale, k_forget);
  EXPECT_EQ(s.peers[0].graceful, 1u);
  EXPECT_EQ(s.peers[0].abnormal, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::stopped);
}

TEST_F(stats_exporter_registry_test, reconnection_between_observations) {
  registry.observe_peers({engine_peer(3, k_start + 1)}, k_start + 2);
  registry.observe_peers({engine_peer(3, k_start + 20)}, k_start + 30);
  auto s = registry.snapshot(k_start + 31, k_stale, k_forget);
  ASSERT_EQ(s.peers.size(), 1u);
  EXPECT_TRUE(s.peers[0].connected);
  EXPECT_EQ(s.peers[0].connected_since, k_start + 20);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
}

TEST_F(stats_exporter_registry_test, restart_after_announced_stop) {
  registry.on_instance(instance(3, true), k_start + 1);
  registry.observe_peers({engine_peer(3, k_start + 1)}, k_start + 2);
  registry.on_instance(instance(3, false), k_start + 10);
  registry.on_instance(instance(3, true), k_start + 15);
  registry.observe_peers({engine_peer(3, k_start + 15)}, k_start + 20);
  auto s = registry.snapshot(k_start + 21, k_stale, k_forget);
  EXPECT_EQ(s.peers[0].graceful, 1u);
  EXPECT_EQ(s.peers[0].abnormal, 0u);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok);

  /* The stop was before this connection: the next loss is abnormal. */
  registry.observe_peers({}, k_start + 40);
  s = registry.snapshot(k_start + 41, k_stale, k_forget);
  EXPECT_EQ(s.peers[0].abnormal, 1u);
}

TEST_F(stats_exporter_registry_test, peer_makes_its_poller_known) {
  registry.observe_peers({engine_peer(7, k_start)}, k_start + 1);
  auto s = registry.snapshot(k_start + 2, k_stale, k_forget);
  ASSERT_EQ(s.pollers.size(), 1u);
  EXPECT_EQ(poller(s, 7).name, "poller-7");
  EXPECT_EQ(poller(s, 7).health, poller_health::ok);
}

TEST_F(stats_exporter_registry_test, silent_poller_is_forgotten) {
  registry.on_instance_status(heartbeat(3), k_start);
  registry.observe_peers({engine_peer(3, k_start)}, k_start);
  registry.observe_peers({}, k_start + 1);
  auto s = registry.snapshot(k_start + k_forget, k_stale, k_forget);
  EXPECT_EQ(s.pollers.size(), 1u);
  s = registry.snapshot(k_start + 1 + k_forget, k_stale, k_forget);
  EXPECT_TRUE(s.pollers.empty());
  EXPECT_TRUE(s.peers.empty());
}

TEST_F(stats_exporter_registry_test, connected_poller_is_never_forgotten) {
  registry.observe_peers({engine_peer(3, k_start)}, k_start);
  auto s = registry.snapshot(k_start + 10 * k_forget, k_stale, k_forget);
  EXPECT_EQ(s.pollers.size(), 1u);
}

TEST_F(stats_exporter_registry_test, zero_forget_after_keeps_pollers) {
  registry.on_instance_status(heartbeat(3), k_start);
  auto s = registry.snapshot(k_start + 100 * k_forget, k_stale, 0);
  EXPECT_EQ(s.pollers.size(), 1u);
}

namespace {

/**
 * @brief persistent cache in a fresh file, Instance and InstanceStatus
 * registered as neb does so that they can be read back.
 */
class stats_exporter_registry_cache_test : public ::testing::Test {
 protected:
  const std::string _path = (std::filesystem::temp_directory_path() /
                             "stats_exporter_registry_test.cache")
                                .string();

  void _remove_files() const {
    for (const char* suffix : {"", ".new", ".old"})
      std::filesystem::remove(_path + suffix);
  }

  std::shared_ptr<persistent_cache> _open_cache() const {
    return std::make_shared<persistent_cache>(
        _path, log_v2::instance().get(log_v2::STATS));
  }

 public:
  void SetUp() override {
    file::disk_accessor::load(100000);
    io::events::instance().register_event(
        neb::pb_instance::static_type(), "Instance",
        &neb::pb_instance::operations, "instances");
    io::events::instance().register_event(
        neb::pb_instance_status::static_type(), "InstanceStatus",
        &neb::pb_instance_status::operations, "instances");
    _remove_files();
  }

  void TearDown() override {
    _remove_files();
    file::disk_accessor::unload();
  }
};

}  // namespace

TEST_F(stats_exporter_registry_cache_test, saved_pollers_are_loaded) {
  {
    poller_registry r(k_start, _open_cache(),
                      log_v2::instance().get(log_v2::STATS));
    r.on_instance(instance(3, true, "26.10.0"), k_start + 1);
    r.on_instance_status(heartbeat(3), k_start + 5);
    r.on_instance(instance(4, false), k_start + 6);
    EXPECT_TRUE(r.save());
    EXPECT_FALSE(r.save()) << "nothing changed since the last save";
  }

  poller_registry loaded(k_start + 100, _open_cache(),
                         log_v2::instance().get(log_v2::STATS));
  EXPECT_EQ(loaded.load(), 2u);
  EXPECT_FALSE(loaded.save()) << "loaded pollers are not changes";
  auto s = loaded.snapshot(k_start + 101, k_stale, k_forget);
  ASSERT_EQ(s.pollers.size(), 2u);
  EXPECT_EQ(poller(s, 3).name, "poller-3");
  EXPECT_EQ(poller(s, 3).version, "26.10.0");
  EXPECT_EQ(poller(s, 3).last_heartbeat, k_start + 5);
  EXPECT_EQ(poller(s, 3).last_seen, k_start + 5);
  EXPECT_EQ(poller(s, 3).health, poller_health::ok)
      << "a loaded poller gets stale_after seconds after the restart";
  EXPECT_EQ(poller(s, 4).health, poller_health::stopped);
  EXPECT_EQ(poller(s, 4).last_stop, k_start + 6);
}

TEST_F(stats_exporter_registry_cache_test, running_change_is_saved_at_once) {
  class no_source : public broker_source {
   public:
    std::vector<peer_view> peers() const override { return {}; }
    void stats(ProcessingStats*, SqlManagerStats*) const override {}
    std::vector<endpoint_view> endpoints() const override { return {}; }
    size_t pool_size() const override { return 1; }
    broker_identity identity() const override { return {}; }
  };
  auto logger = log_v2::instance().get(log_v2::STATS);
  /* The stream is never stopped, as when cbd is killed. */
  auto registry =
      std::make_shared<poller_registry>(k_start, _open_cache(), logger);
  stream s(std::make_shared<exporter_config>(), registry,
           std::make_shared<no_source>(), nullptr,
           std::make_shared<asio::io_context>(), logger, k_start);

  for (bool running : {false, true}) {
    auto event = std::make_shared<neb::pb_instance>();
    event->mut_obj() = instance(3, running);
    EXPECT_EQ(s.write(event), 1);

    poller_registry loaded(k_start, _open_cache(), logger);
    ASSERT_EQ(loaded.load(), 1u) << "running=" << running;
    auto snapshot = loaded.snapshot(k_start + 1, k_stale, k_forget);
    EXPECT_EQ(poller(snapshot, 3).running, running);
  }
}

TEST_F(stats_exporter_registry_cache_test, no_file_loads_nothing) {
  poller_registry r(k_start, _open_cache(),
                    log_v2::instance().get(log_v2::STATS));
  EXPECT_EQ(r.load(), 0u);
}
