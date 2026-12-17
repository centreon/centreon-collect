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

#include "com/centreon/broker/rrd/retention_manager.hh"

#include <gtest/gtest.h>
#include <unistd.h>

#include <fstream>

#include "bbdo/storage.pb.h"
#include "com/centreon/broker/rrd/lib.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "test_rrd_files.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::rrd;
using namespace com::centreon::broker::rrd::test;
using namespace std::chrono_literals;

namespace {
constexpr uint64_t t0 = 1'700'002'800;
constexpr uint32_t interval = 60;
const retention_manager::file_params gauge{interval, 86400,
                                           Metric_ValueType_GAUGE};
const retention_manager::file_params counter{interval, 86400,
                                             Metric_ValueType_COUNTER};

/**
 * Merges run on a local io_context, run by the test, and the clock is set by
 * the test.
 */
class rrd_retention_manager_test : public ::testing::Test {
 protected:
  test_rrd_dir _metrics{"rrd_retention_metrics"};
  test_rrd_dir _status{"rrd_retention_status"};
  boost::asio::io_context _io_context;
  retention_manager::clock::time_point _now =
      retention_manager::clock::time_point() + 1000h;
  std::atomic<int> _flushes{0};
  retention_config _config;

  void SetUp() override {
    _config.metrics_dir = _metrics.path();
    _config.status_dir = _status.path();
    _config.orphan_interval = 3600;
    _config.merge_samples_threshold = 100;
  }

  /**
   * Runs the merges still posted before destroying the manager: its stop()
   * waits for them, and a test that fails between two run_one() would hang
   * instead of failing.
   */
  struct manager_deleter {
    boost::asio::io_context* io_context;
    void operator()(retention_manager* m) const {
      io_context->restart();
      io_context->poll();
      delete m;
    }
  };
  using manager_ptr = std::unique_ptr<retention_manager, manager_deleter>;

  manager_ptr _manager(const retention_config& config) {
    return manager_ptr(
        new retention_manager(
            config, [this](const std::filesystem::path&) { ++_flushes; },
            _io_context, [this] { return _now; }),
        manager_deleter{&_io_context});
  }

  manager_ptr _manager() { return _manager(_config); }

  /** Start the merges that are due and run them all. */
  void _run(retention_manager& m) {
    m.evaluate();
    _io_context.restart();
    _io_context.poll();
    ASSERT_TRUE(m.idle());
  }

  static size_t _stat(const retention_manager& m, const char* name) {
    nlohmann::json tree;
    m.statistics(tree);
    return tree[name].get<size_t>();
  }

  std::filesystem::path _rrd(uint64_t id) const {
    return _metrics.path() / fmt::format("{}.rrd", id);
  }
};
}  // namespace

TEST_F(rrd_retention_manager_test, route_from_the_last_refusal) {
  auto m = _manager();
  retention_manager::key k{1, false};
  ASSERT_EQ(m->route(k, t0), retention_manager::route_decision::write);
  m->add(k, gauge, {t0 - 60, 1}, t0);
  ASSERT_EQ(m->route(k, t0 - 120), retention_manager::route_decision::buffer);
  ASSERT_EQ(m->route(k, t0), retention_manager::route_decision::duplicate);
  ASSERT_EQ(m->route(k, t0 + 60), retention_manager::route_decision::write);
  m->written(k, t0 + 60);
  ASSERT_EQ(m->route(k, t0 + 30), retention_manager::route_decision::buffer);
  ASSERT_EQ(m->route({1, true}, t0), retention_manager::route_decision::write);
}

/* has_buffers() follows the buffers, those found on disk at start included. */
TEST_F(rrd_retention_manager_test, has_buffers_follows_the_buffers) {
  {
    auto m = _manager();
    ASSERT_FALSE(m->has_buffers());
    m->add({1, false}, gauge, {t0, 1}, 0);
    ASSERT_TRUE(m->has_buffers());
    m->remove({1, false});
    ASSERT_FALSE(m->has_buffers());
    m->add({2, false}, gauge, {t0, 1}, 0);
  }
  auto m = _manager();
  ASSERT_TRUE(m->has_buffers());
}

/* Without buffer, evaluate() posts no job, except to log a summary of the
 * last merges. */
TEST_F(rrd_retention_manager_test, evaluate_without_buffer) {
  auto m = _manager();
  m->evaluate();
  _io_context.restart();
  ASSERT_EQ(_io_context.poll(), 0u);

  m->add({1, false}, gauge, {t0 + 60, 1}, 0);
  _now += 3600s;
  _run(*m);
  ASSERT_FALSE(m->has_buffers());

  // The merge is not summarized yet.
  _now += retention_manager::scan_interval;
  m->evaluate();
  _io_context.restart();
  ASSERT_EQ(_io_context.poll(), 1u);

  _now += retention_manager::summary_interval;
  _run(*m);
  _now += retention_manager::scan_interval;
  m->evaluate();
  _io_context.restart();
  ASSERT_EQ(_io_context.poll(), 0u);
}

/* The header gives the exact number of points without reading them. */
TEST_F(rrd_retention_manager_test, read_header_counts_the_points) {
  auto m = _manager();
  for (uint64_t i = 0; i < 3; ++i)
    m->add({1, false}, gauge, {t0 + i * 60, 1.5}, 0);
  for (uint64_t i = 0; i < 2; ++i)
    m->add({2, true}, gauge, {t0 + i * 60, 2}, 0);
  m->stop();

  auto header =
      retention_manager::read_header(_metrics.path() / "1.prot", false);
  ASSERT_TRUE(header);
  ASSERT_EQ(header->interval, interval);
  ASSERT_EQ(header->points, 3u);
  header = retention_manager::read_header(_status.path() / "2.prot", true);
  ASSERT_TRUE(header);
  ASSERT_EQ(header->points, 2u);
}

/* A truncated buffer file is rejected, and removed at start. */
TEST_F(rrd_retention_manager_test, truncated_buffer_file_removed) {
  {
    auto m = _manager();
    for (uint64_t i = 0; i < 3; ++i)
      m->add({1, false}, gauge, {t0 + i * 60, 1.5}, 0);
  }
  auto path = _metrics.path() / "1.prot";
  std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
  ASSERT_FALSE(retention_manager::read_header(path, false));

  auto m = _manager();
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_FALSE(std::filesystem::exists(path));
}

// A buffer file that can't be opened is not corrupted: it is kept, ignored
// while it can't be read, and found again once it can.
TEST_F(rrd_retention_manager_test, unopenable_buffer_file_kept) {
  if (::geteuid() == 0)
    GTEST_SKIP() << "root ignores the permissions of the files";
  {
    auto m = _manager();
    for (uint64_t i = 0; i < 3; ++i)
      m->add({1, false}, gauge, {t0 + i * 60, 1.5}, 0);
  }
  auto path = _metrics.path() / "1.prot";
  std::filesystem::permissions(path, std::filesystem::perms::none);
  ASSERT_THROW(retention_manager::read_header(path, false),
               com::centreon::exceptions::msg_fmt);
  {
    auto m = _manager();
    ASSERT_EQ(m->buffer_points({1, false}), 0u);
  }
  ASSERT_TRUE(std::filesystem::exists(path));

  std::filesystem::permissions(path, std::filesystem::perms::owner_read |
                                         std::filesystem::perms::owner_write);
  auto m = _manager();
  ASSERT_EQ(m->buffer_points({1, false}), 3u);
}

/* Files left by an interrupted merge are removed at start. */
TEST_F(rrd_retention_manager_test, interrupted_merge_files_removed) {
  std::ofstream(_metrics.path() / "5.rrd.tmp") << "x";
  std::ofstream(_metrics.path() / "5.rrd.to_merge") << "x";
  auto m = _manager();
  ASSERT_FALSE(std::filesystem::exists(_metrics.path() / "5.rrd.tmp"));
  ASSERT_FALSE(std::filesystem::exists(_metrics.path() / "5.rrd.to_merge"));
}

/* Above the memory limit, the biggest buffers go to disk until the memory of
 * the points is under half the limit; their points are still counted. The
 * flat part of each buffer (256 bytes) is not in the limit. */
TEST_F(rrd_retention_manager_test, memory_limit_spills_the_biggest) {
  _config.memory_limit = 8192;
  auto m = _manager();
  for (uint64_t i = 0; i < 2; ++i)
    m->add({2, false}, gauge, {t0 + i * 60, 1}, 0);
  for (uint64_t i = 0; i < 400; ++i) {
    m->add({1, false}, gauge, {t0 + i * 60, 1}, 0);
    ASSERT_LE(m->memory(), _config.memory_limit + 2 * 256);
  }
  ASSERT_TRUE(std::filesystem::exists(_metrics.path() / "1.prot"));
  ASSERT_FALSE(std::filesystem::exists(_metrics.path() / "2.prot"));
  ASSERT_EQ(m->buffer_points({1, false}), 400u);
  ASSERT_EQ(m->buffer_points({2, false}), 2u);
}

/* Many buffers whose flat parts exceed the limit, with few points: nothing
 * goes to disk, writing would free nothing. */
TEST_F(rrd_retention_manager_test, memory_limit_ignores_the_flat_parts) {
  _config.memory_limit = 1024;
  auto m = _manager();
  for (uint64_t id = 1; id <= 10; ++id)
    m->add({id, false}, gauge, {t0, 1}, 0);
  ASSERT_GT(m->memory(), _config.memory_limit);
  for (uint64_t id = 1; id <= 10; ++id) {
    ASSERT_FALSE(
        std::filesystem::exists(_metrics.path() / fmt::format("{}.prot", id)));
    ASSERT_EQ(m->buffer_points({id, false}), 1u);
  }
}

/* Batches appended to a buffer file are all merged; for a time given twice,
 * the last point received wins. */
TEST_F(rrd_retention_manager_test, appended_batches_merged) {
  _config.memory_limit = 1;
  auto m = _manager();
  m->add({1, false}, gauge, {t0 + 60, 1}, 0);
  m->add({1, false}, gauge, {t0 + 120, 2}, 0);
  m->add({1, false}, gauge, {t0 + 60, 3}, 0);
  ASSERT_EQ(m->memory(), 256u);
  ASSERT_EQ(m->buffer_points({1, false}), 3u);

  _now += 3600s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_FALSE(std::filesystem::exists(_metrics.path() / "1.prot"));
  auto rows = fetch(_rrd(1), t0, t0 + 120, 60);
  ASSERT_EQ(rows[t0 + 60], 3);
  ASSERT_EQ(rows[t0 + 120], 2);
}

/* The orphans first, then the biggest buffers, then the finished episodes. */
TEST_F(rrd_retention_manager_test, merge_order) {
  _config.merge_samples_threshold = 4;
  auto m = _manager();
  m->add({1, false}, gauge, {t0, 1}, 0);
  _now += 3000s;
  for (uint64_t i = 0; i < 4; ++i)
    m->add({2, false}, gauge, {t0 + i * 60, 1}, 0);
  m->add({3, false}, gauge, {t0, 1}, 0);
  m->event_received();
  _now += 600s;

  m->evaluate();
  _io_context.restart();
  ASSERT_EQ(_io_context.run_one(), 1u);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_EQ(m->buffer_points({2, false}), 4u);
  ASSERT_EQ(m->buffer_points({3, false}), 1u);
  ASSERT_EQ(_io_context.run_one(), 1u);
  ASSERT_EQ(m->buffer_points({2, false}), 0u);
  ASSERT_EQ(m->buffer_points({3, false}), 1u);
  ASSERT_EQ(_io_context.run_one(), 1u);
  ASSERT_EQ(m->buffer_points({3, false}), 0u);
  _io_context.poll();
  ASSERT_TRUE(m->idle());
  ASSERT_EQ(_stat(*m, "retention_merges"), 3u);
}

/* A buffer over the size threshold is merged once its burst is over, in one
 * go, not cut at the threshold. */
TEST_F(rrd_retention_manager_test, burst_merged_once_settled) {
  _config.merge_samples_threshold = 4;
  auto m = _manager();
  for (uint64_t i = 0; i < 6; ++i)
    m->add({1, false}, gauge, {t0 + i * 60, 1}, 0);
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 6u);

  _now += retention_manager::settle_delay;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_EQ(_stat(*m, "retention_merges"), 1u);
}

/* A buffer that never pauses is merged anyway at 4 times the threshold. */
TEST_F(rrd_retention_manager_test, endless_burst_merged_at_four_thresholds) {
  _config.merge_samples_threshold = 4;
  auto m = _manager();
  for (uint64_t i = 0; i < 16; ++i)
    m->add({1, false}, gauge, {t0 + i * 60, 1}, 0);
  _now += retention_manager::scan_interval;
  m->add({1, false}, gauge, {t0 + 16 * 60, 1}, 0);
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
}

/* An episode whose late points reach the last update of the file refused at
 * its start is complete: merged once settled, below the size threshold and
 * without waiting for the end of its episode. */
TEST_F(rrd_retention_manager_test, complete_episode_merged_once_settled) {
  auto m = _manager();
  m->add({1, false}, gauge, {t0, 1}, t0 + 180);
  m->add({1, false}, gauge, {t0 + 60, 2}, 0);
  m->add({1, false}, gauge, {t0 + 120, 3}, 0);
  m->add({2, false}, gauge, {t0, 1}, t0 + 240);
  m->add({2, false}, gauge, {t0 + 60, 2}, 0);
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 3u);

  _now += retention_manager::settle_delay;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  // The points of t0 + 120 and t0 + 180 are missing: the episode goes on.
  ASSERT_EQ(m->buffer_points({2, false}), 2u);
  auto rows = fetch(_rrd(1), t0, t0 + 120, 60);
  ASSERT_EQ(rows[t0 + 120], 3);
}

/* While the whole flow is paused, a silent buffer is not a finished episode;
 * it is merged as an orphan. */
TEST_F(rrd_retention_manager_test, paused_flow_waits_for_orphan) {
  auto m = _manager();
  m->add({1, false}, gauge, {t0, 1}, 0);
  _now += 600s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 1u);
  m->event_received();
  _now += 2s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);

  m->add({2, false}, gauge, {t0, 1}, 0);
  _now += 3599s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({2, false}), 1u);
  _now += 2s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({2, false}), 0u);
}

/* A failed merge is retried after retry_delay, then after a doubled delay;
 * its points are kept until a merge succeeds. */
TEST_F(rrd_retention_manager_test, failed_merge_retried_with_doubled_delay) {
  std::ofstream(_rrd(1)) << "not an RRD file";
  auto m = _manager();
  m->add({1, false}, gauge, {t0, 1}, 0);
  _now += 3600s;
  _run(*m);
  ASSERT_EQ(_flushes, 1);
  ASSERT_EQ(m->buffer_points({1, false}), 1u);
  ASSERT_EQ(_stat(*m, "retention_failing_buffers"), 1u);

  // Steps of at least scan_interval, so that each _run() scans the buffers.
  _now += retention_manager::retry_delay - 2s;
  _run(*m);
  ASSERT_EQ(_flushes, 1);
  _now += 2s;
  _run(*m);
  ASSERT_EQ(_flushes, 2);
  _now += 2 * retention_manager::retry_delay - 2s;
  _run(*m);
  ASSERT_EQ(_flushes, 2);
  _now += 2s;
  _run(*m);
  ASSERT_EQ(_flushes, 3);

  std::filesystem::remove(_rrd(1));
  _now += 4 * retention_manager::retry_delay;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_EQ(_stat(*m, "retention_failing_buffers"), 0u);
  ASSERT_TRUE(std::filesystem::exists(_rrd(1)));
}

/* The points of a failed merge go to the buffer file at once: a crash of cbd
 * before the next merge does not lose them. */
TEST_F(rrd_retention_manager_test, failed_merge_points_written_to_disk) {
  std::ofstream(_rrd(1)) << "not an RRD file";
  auto m = _manager();
  m->add({1, false}, gauge, {t0, 1}, 0);
  m->add({1, false}, gauge, {t0 + 60, 2}, 0);
  _now += 3600s;
  _run(*m);
  ASSERT_EQ(_stat(*m, "retention_failing_buffers"), 1u);
  ASSERT_EQ(m->buffer_points({1, false}), 2u);
  ASSERT_EQ(m->memory(), 256u);
  auto header =
      retention_manager::read_header(_metrics.path() / "1.prot", false);
  ASSERT_TRUE(header);
  ASSERT_EQ(header->points, 2u);

  std::filesystem::remove(_rrd(1));
  _now += retention_manager::retry_delay;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_FALSE(std::filesystem::exists(_metrics.path() / "1.prot"));
  ASSERT_EQ(fetch(_rrd(1), t0, t0 + 60, 60)[t0 + 60], 2);
}

/* stop() writes the buffers; the next manager finds them and merges them. */
TEST_F(rrd_retention_manager_test, buffers_kept_across_restart) {
  {
    auto m = _manager();
    m->add({1, false}, gauge, {t0 + 60, 4}, 0);
    m->add({1, false}, gauge, {t0 + 120, 5}, 0);
    m->add({2, true}, gauge, {t0 + 60, 1}, 0);
    m->stop();
  }
  auto m = _manager();
  ASSERT_EQ(m->buffer_points({1, false}), 2u);
  ASSERT_EQ(m->buffer_points({2, true}), 1u);
  _now += 3600s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_EQ(m->buffer_points({2, true}), 0u);
  ASSERT_EQ(fetch(_rrd(1), t0, t0 + 120, 60)[t0 + 120], 5);
  ASSERT_EQ(fetch(_status.path() / "2.rrd", t0, t0 + 60, 60)[t0 + 60], 75);
}

/* Two outputs have their own buffers and files. */
TEST_F(rrd_retention_manager_test, two_managers_independent) {
  test_rrd_dir other{"rrd_retention_other"};
  retention_config other_config = _config;
  other_config.metrics_dir = other.path();
  other_config.status_dir = other.path();
  auto m1 = _manager();
  auto m2 = _manager(other_config);
  m1->add({1, false}, gauge, {t0, 1}, 0);
  m2->add({1, false}, gauge, {t0, 2}, 0);
  m2->add({1, false}, gauge, {t0 + 60, 2}, 0);
  m1->stop();
  ASSERT_TRUE(std::filesystem::exists(_metrics.path() / "1.prot"));
  ASSERT_FALSE(std::filesystem::exists(other.path() / "1.prot"));
  ASSERT_EQ(m2->buffer_points({1, false}), 2u);
  ASSERT_EQ(m1->buffer_points({1, false}), 1u);
}

/* The points received during a rebuild are not merged; they are given back in
 * their arrival order at its end. */
TEST_F(rrd_retention_manager_test, rebuild_points_taken_back) {
  auto m = _manager();
  m->add({1, false}, gauge, {t0 + 60, 1}, 0, true);
  m->add({1, false}, gauge, {t0, 2}, 0, true);
  _now += 7200s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 2u);
  auto taken = m->take_rebuilt({1, false});
  ASSERT_EQ(taken.points.size(), 2u);
  ASSERT_EQ(taken.points[0].time, t0 + 60);
  ASSERT_EQ(taken.points[1].time, t0);
  ASSERT_EQ(taken.params.interval, interval);
  ASSERT_EQ(_stat(*m, "retention_buffers"), 0u);
}

/* After its merge, a COUNTER buffer keeps its last point as primer, and is
 * removed once orphaned. */
TEST_F(rrd_retention_manager_test, counter_primer_dropped_when_orphaned) {
  auto m = _manager();
  m->add({1, false}, counter, {t0, 100}, 0);
  _now += 3600s;
  _run(*m);
  ASSERT_EQ(m->buffer_points({1, false}), 0u);
  ASSERT_EQ(_stat(*m, "retention_buffers"), 1u);
  _now += 2s;
  _run(*m);
  ASSERT_EQ(_stat(*m, "retention_buffers"), 0u);
  ASSERT_EQ(m->memory(), 0u);
}
