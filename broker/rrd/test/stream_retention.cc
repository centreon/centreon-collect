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

#include "com/centreon/broker/rrd/stream.hh"

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <thread>

#include "bbdo/storage/metric.hh"
#include "bbdo/storage/status.hh"
#include "com/centreon/broker/rrd/internal.hh"
#include "test_rrd_files.hh"

#include <absl/cleanup/cleanup.h>
#include <absl/synchronization/notification.h>

using namespace com::centreon::broker;
using namespace com::centreon::broker::rrd;
using namespace com::centreon::broker::rrd::test;

namespace {
constexpr uint64_t t0 = 1'700'002'800;
constexpr uint32_t interval = 60;

class rrd_stream_retention_test : public ::testing::Test {
 protected:
  test_rrd_dir _metrics{"rrd_stream_metrics"};
  test_rrd_dir _status{"rrd_stream_status"};
  retention_config _config;
  std::unique_ptr<rrd::stream<lib>> _stream;

  void SetUp() override {
    _config.metrics_dir = _metrics.path();
    _config.status_dir = _status.path();
  }

  void TearDown() override {
    if (_stream)
      _stream->stop();
    _stream.reset();
  }

  void _open() {
    _stream = std::make_unique<rrd::stream<lib>>(_metrics.path(),
                                                 _status.path(), 0, _config);
  }

  void _metric(uint64_t id,
               uint64_t time,
               double value,
               Metric_ValueType type = Metric_ValueType_GAUGE) {
    auto m = std::make_shared<storage::pb_metric>();
    m->mut_obj().set_metric_id(id);
    m->mut_obj().set_time(time);
    m->mut_obj().set_value(value);
    m->mut_obj().set_interval(interval);
    m->mut_obj().set_rrd_len(86400);
    m->mut_obj().set_value_type(type);
    ASSERT_EQ(_stream->write(m), 1);
  }

  /** A rebuild message of metric 1 (index 10); the points have the status 0
   * unless statuses gives them one. */
  void _rebuild(RebuildMessage_State state,
                const std::vector<std::pair<uint64_t, double>>& pts = {},
                const std::vector<uint32_t>& statuses = {}) {
    auto r = std::make_shared<storage::pb_rebuild_message>();
    r->mut_obj().set_state(state);
    if (state == RebuildMessage_State_DATA) {
      Timeserie& ts = (*r->mut_obj().mutable_timeserie())[1];
      ts.set_data_source_type(0);
      ts.set_check_interval(interval);
      ts.set_rrd_retention(86400);
      for (size_t i = 0; i < pts.size(); ++i) {
        Point* p = ts.add_pts();
        p->set_ctime(pts[i].first);
        p->set_value(pts[i].second);
        p->set_status(statuses.empty() ? 0 : statuses[i]);
      }
    } else
      (*r->mut_obj().mutable_metric_to_index_id())[1] = 10;
    ASSERT_EQ(_stream->write(r), 1);
  }

  std::filesystem::path _rrd(uint64_t id) const {
    return _metrics.path() / fmt::format("{}.rrd", id);
  }

  /** Wait for the merge of a buffer, calling flush() as the failover does
   * when its queue is empty: a buffer is merged once it stopped receiving
   * points, which no write() follows here. */
  bool _merged(const retention_manager::key& k) {
    return wait_for([this, &k] {
      _stream->flush();
      return _stream->retention().buffer_points(k) == 0 &&
             _stream->retention().idle();
    });
  }
};
}  // namespace

/* A point at the last update of the file is a duplicate: not buffered. */
TEST_F(rrd_stream_retention_test, duplicate_not_buffered) {
  _open();
  _metric(1, t0 + 60, 1);
  _metric(1, t0 + 120, 2);
  _metric(1, t0 + 120, 3);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 120));
  ASSERT_EQ(fetch(_rrd(1), t0, t0 + 120, 60)[t0 + 120], 2);
}

/* Points in order never go to the retention. */
TEST_F(rrd_stream_retention_test, ordered_counter_not_buffered) {
  _open();
  for (uint64_t i = 1; i <= 10; ++i)
    _metric(1, t0 + i * 60, i * 600.0, Metric_ValueType_COUNTER);
  nlohmann::json tree;
  _stream->statistics(tree);
  ASSERT_EQ(tree["retention_buffers"].get<size_t>(), 0u);
  ASSERT_NEAR(fetch(_rrd(1), t0, t0 + 600, 60)[t0 + 600], 10, 0.001);
}

/* A late point is buffered, merged into its row, and the next point is
 * written directly. */
TEST_F(rrd_stream_retention_test, late_point_merged) {
  _config.merge_samples_threshold = 1;
  _open();
  for (uint64_t i = 1; i <= 10; ++i)
    if (i != 3)
      _metric(1, t0 + i * 60, i);
  _metric(1, t0 + 180, 42);
  ASSERT_TRUE(_merged({1, false}));
  auto rows = fetch(_rrd(1), t0, t0 + 600, 60);
  ASSERT_EQ(rows[t0 + 180], 42);
  ASSERT_EQ(rows[t0 + 240], 4);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 600));

  _metric(1, t0 + 660, 11);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 660));
}

/* At stop, the buffered points are written to the buffer file. */
TEST_F(rrd_stream_retention_test, stop_writes_the_buffers) {
  _open();
  _metric(1, t0 + 120, 1);
  _metric(1, t0 + 60, 2);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 1u);
  _stream->stop();
  ASSERT_TRUE(std::filesystem::exists(_metrics.path() / "1.prot"));
}

/* During a rebuild, the points of the metric are postponed; at its end they
 * are written, except the one at the last time written by the rebuild. */
TEST_F(rrd_stream_retention_test, rebuild_postpones_points) {
  _open();
  _metric(1, t0 + 60, 1);
  _rebuild(RebuildMessage_State_START);
  ASSERT_FALSE(std::filesystem::exists(_rrd(1)));
  _metric(1, t0 + 600, 99);
  _metric(1, t0 + 660, 7);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 2u);

  std::vector<std::pair<uint64_t, double>> pts;
  for (uint64_t i = 1; i <= 10; ++i)
    pts.emplace_back(t0 + i * 60, 5);
  _rebuild(RebuildMessage_State_DATA, pts);
  ASSERT_TRUE(std::filesystem::exists(_status.path() / "10.rrd"));
  _rebuild(RebuildMessage_State_END);

  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 660));
  auto rows = fetch(_rrd(1), t0, t0 + 660, 60);
  ASSERT_EQ(rows[t0 + 600], 5);
  ASSERT_EQ(rows[t0 + 660], 7);
}

/* A rebuild writes an unknown status as U, as a direct write does: the status
 * graph has a hole there instead of the previous state spread over it. */
TEST_F(rrd_stream_retention_test, rebuild_writes_unknown_status) {
  _open();
  _rebuild(RebuildMessage_State_START);
  std::vector<std::pair<uint64_t, double>> pts;
  std::vector<uint32_t> statuses;
  for (uint64_t i = 1; i <= 10; ++i) {
    pts.emplace_back(t0 + i * 60, 5);
    statuses.push_back(i >= 5 && i <= 7 ? 3 : 0);
  }
  _rebuild(RebuildMessage_State_DATA, pts, statuses);
  _rebuild(RebuildMessage_State_END);

  auto rows = fetch(_status.path() / "10.rrd", t0, t0 + 600, 60);
  ASSERT_EQ(rows[t0 + 240], 100);
  for (uint64_t i = 5; i <= 7; ++i)
    ASSERT_TRUE(std::isnan(rows[t0 + i * 60])) << "row " << i;
  ASSERT_EQ(rows[t0 + 480], 100);
}

/* A graph removed during its rebuild is no longer rebuilt: its next points
 * are written to a new file instead of a postponed buffer that no end of
 * rebuild would take. */
TEST_F(rrd_stream_retention_test, removed_graph_no_longer_rebuilt) {
  _open();
  _rebuild(RebuildMessage_State_START);
  _metric(1, t0 + 60, 1);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 1u);

  auto r = std::make_shared<storage::pb_remove_graph_message>();
  r->mut_obj().add_metric_ids(1);
  r->mut_obj().add_index_ids(10);
  ASSERT_EQ(_stream->write(r), 1);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);

  _metric(1, t0 + 120, 2);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 120));
}

/* A point postponed during a rebuild and older than the last point of the
 * rebuild is refused by the rebuilt file: it goes to the retention and is
 * merged, as data_bin may not contain it. */
TEST_F(rrd_stream_retention_test, postponed_point_older_than_rebuild_merged) {
  _config.merge_samples_threshold = 1;
  _open();
  _rebuild(RebuildMessage_State_START);
  _metric(1, t0 + 300, 42);
  std::vector<std::pair<uint64_t, double>> pts;
  for (uint64_t i = 1; i <= 10; ++i)
    pts.emplace_back(t0 + i * 60, 5);
  _rebuild(RebuildMessage_State_DATA, pts);
  _rebuild(RebuildMessage_State_END);

  ASSERT_TRUE(_merged({1, false}));
  auto rows = fetch(_rrd(1), t0, t0 + 600, 60);
  ASSERT_EQ(rows[t0 + 300], 42);
  ASSERT_EQ(rows[t0 + 360], 5);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 600));
}

/* The metrics and statuses of BBDO 2 are written as those of BBDO 3. */
TEST_F(rrd_stream_retention_test, legacy_metric_and_status) {
  _open();
  for (uint64_t i = 1; i <= 2; ++i) {
    auto m = std::make_shared<storage::metric>();
    m->metric_id = 1;
    m->time = t0 + i * 60;
    m->value = i;
    m->interval = interval;
    m->rrd_len = 86400;
    m->value_type = Metric_ValueType_GAUGE;
    ASSERT_EQ(_stream->write(m), 1);

    auto st = std::make_shared<storage::status>();
    st->index_id = 10;
    st->time = t0 + i * 60;
    st->interval = interval;
    st->rrd_len = 86400;
    st->state = i - 1;
    ASSERT_EQ(_stream->write(st), 1);
  }
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 120));
  ASSERT_EQ(fetch(_rrd(1), t0, t0 + 120, 60)[t0 + 120], 2);
  ASSERT_EQ(fetch(_status.path() / "10.rrd", t0, t0 + 120, 60)[t0 + 120], 75);
}

/* A second start of the rebuild of a metric keeps the points postponed since
 * the first one: they are acknowledged. */
TEST_F(rrd_stream_retention_test, second_rebuild_start_keeps_postponed_points) {
  _open();
  _rebuild(RebuildMessage_State_START);
  _metric(1, t0 + 660, 7);
  _rebuild(RebuildMessage_State_START);
  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 1u);

  std::vector<std::pair<uint64_t, double>> pts;
  for (uint64_t i = 1; i <= 10; ++i)
    pts.emplace_back(t0 + i * 60, 5);
  _rebuild(RebuildMessage_State_DATA, pts);
  _rebuild(RebuildMessage_State_END);

  ASSERT_EQ(_stream->retention().buffer_points({1, false}), 0u);
  ASSERT_EQ(lib::last_update(_rrd(1)), static_cast<time_t>(t0 + 660));
  ASSERT_EQ(fetch(_rrd(1), t0, t0 + 660, 60)[t0 + 660], 7);
}

/* A point of a metric without buffer is written without merge_guard: it does
 * not wait while another file is merged, or written under a merge_guard. */
TEST_F(rrd_stream_retention_test, write_without_buffer_takes_no_merge_guard) {
  _open();
  // A buffer for metric 1: the stream has buffers.
  _stream->retention().add(
      {1, false}, {interval, 86400, Metric_ValueType_GAUGE}, {t0, 1}, 0);
  // A merge_guard on metric 1 holds the mutex of the merges.
  absl::Notification held;
  absl::Notification release;
  std::thread holder([&] {
    retention_manager::merge_guard lock(&_stream->retention(), {1, false});
    held.Notify();
    release.WaitForNotification();
  });
  absl::Cleanup join_holder = [&] {
    if (!release.HasBeenNotified())
      release.Notify();
    holder.join();
  };
  ASSERT_TRUE(held.WaitForNotificationWithTimeout(absl::Seconds(10)));

  std::atomic<bool> written{false};
  std::thread writer([&] {
    _metric(2, t0 + 60, 5);
    written = true;
  });
  EXPECT_TRUE(wait_for([&] { return written.load(); }));
  release.Notify();
  writer.join();
  EXPECT_EQ(lib::last_update(_rrd(2)), static_cast<time_t>(t0 + 60));
}
