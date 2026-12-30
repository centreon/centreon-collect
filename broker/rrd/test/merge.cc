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

#include "com/centreon/broker/rrd/merge.hh"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include "com/centreon/broker/rrd/lib.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/log_v2/log_v2.hh"
#include "test_rrd_files.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::rrd;
using namespace com::centreon::broker::rrd::test;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace {
constexpr uint32_t interval = 300;
constexpr uint32_t rrd_len = 7 * 24 * 3600;
// A multiple of 3600: the rows of 5 minutes and of one hour end on it.
constexpr uint64_t t0 = 1'700'002'800;

using flush_fn = std::function<void(const std::filesystem::path&)>;

class rrd_merge_test : public ::testing::Test {
 protected:
  test_rrd_dir _dir{"rrd_merge"};
  std::filesystem::path _path = _dir.path() / "1.rrd";

  /** Create the file as the stream does, then write the points to it. */
  void _create(Metric_ValueType value_type,
               const std::vector<std::pair<uint64_t, std::string>>& pts) {
    lib l(_dir.path(), 0);
    l.open(_path, rrd_len, pts.front().first - 1, interval, value_type);
    for (auto& [t, v] : pts)
      ASSERT_EQ(l.update(t, v).outcome, update_outcome::written) << t;
  }

  /** Points every 5 minutes from t0 + 300 to end, of value v. */
  static std::vector<std::pair<uint64_t, std::string>> _flat(
      uint64_t end,
      const std::string& v) {
    std::vector<std::pair<uint64_t, std::string>> retval;
    for (uint64_t t = t0 + 300; t <= end; t += 300)
      retval.emplace_back(t, v);
    return retval;
  }

  merge_result _merge(
      std::vector<retention_point> pts,
      Metric_ValueType value_type = Metric_ValueType_GAUGE,
      std::optional<retention_point> primer = std::nullopt,
      const flush_fn& flush = [](const std::filesystem::path&) {}) {
    merge_request req;
    req.rrd_path = _path;
    req.interval = interval;
    req.rrd_len = rrd_len;
    req.value_type = value_type;
    req.points = std::move(pts);
    req.primer = primer;
    return merge_into_rrd(req, flush, log_v2::instance().get(log_v2::RRD));
  }
};
}  // namespace

TEST(rrd_merge_format_test, values_as_the_direct_write) {
  ASSERT_EQ(rrd_value(1.5, Metric_ValueType_GAUGE, false), "1.500000");
  ASSERT_EQ(rrd_value(12.7, Metric_ValueType_COUNTER, false), "12");
  ASSERT_EQ(rrd_value(12.7, Metric_ValueType_ABSOLUTE, false), "12");
  ASSERT_EQ(rrd_value(-3.2, Metric_ValueType_DERIVE, false), "-3");
  ASSERT_EQ(rrd_value(0, Metric_ValueType_GAUGE, true), "100");
  ASSERT_EQ(rrd_value(1, Metric_ValueType_GAUGE, true), "75");
  ASSERT_EQ(rrd_value(2, Metric_ValueType_GAUGE, true), "0");
  ASSERT_EQ(rrd_value(3, Metric_ValueType_GAUGE, true), "U");
}

TEST(rrd_merge_format_test, sorted_unique_keeps_the_last_received) {
  auto pts = sorted_unique({{30, 1}, {10, 2}, {20, 3}, {10, 4}, {30, 5}});
  ASSERT_EQ(pts.size(), 3u);
  ASSERT_EQ(pts[0].time, 10u);
  ASSERT_EQ(pts[0].value, 4);
  ASSERT_EQ(pts[1].time, 20u);
  ASSERT_EQ(pts[2].time, 30u);
  ASSERT_EQ(pts[2].value, 5);
}

TEST(rrd_merge_format_test, unknown_before_a_gap_and_at_the_end_of_the_hour) {
  auto [start, updates] =
      temp_updates({{t0 + 300, 1}, {t0 + 600, 2}, {t0 + 1800, 3}}, std::nullopt,
                   interval, Metric_ValueType_GAUGE, false, true);
  ASSERT_EQ(start, static_cast<time_t>(t0));
  std::vector<std::string> expected{
      fmt::format("{}:1.000000", t0 + 300),
      fmt::format("{}:2.000000", t0 + 600), fmt::format("{}:U", t0 + 1500),
      fmt::format("{}:3.000000", t0 + 1800), fmt::format("{}:U", t0 + 3600)};
  ASSERT_EQ(updates, expected);
}

/* A point less than two intervals after the previous one follows it (jitter of
 * the checks); from two intervals, the time between them is a gap. */
TEST(rrd_merge_format_test, unknown_only_from_two_intervals) {
  auto [start, updates] = temp_updates(
      {{t0 + 300, 1}, {t0 + 607, 2}, {t0 + 1206, 3}, {t0 + 1806, 4}},
      retention_point{t0 + 1, 0}, interval, Metric_ValueType_COUNTER, false,
      false);
  ASSERT_EQ(start, static_cast<time_t>(t0 + 1 - interval));
  std::vector<std::string> expected{
      fmt::format("{}:0", t0 + 1),    fmt::format("{}:1", t0 + 300),
      fmt::format("{}:2", t0 + 607),  fmt::format("{}:3", t0 + 1206),
      fmt::format("{}:U", t0 + 1506), fmt::format("{}:4", t0 + 1806)};
  ASSERT_EQ(updates, expected);
}

TEST(rrd_merge_format_test, old_primer_is_separated_by_unknown) {
  auto [start, updates] =
      temp_updates({{t0 + 3000, 50}}, retention_point{t0, 10}, interval,
                   Metric_ValueType_COUNTER, false, false);
  ASSERT_EQ(start, static_cast<time_t>(t0 - interval));
  std::vector<std::string> expected{fmt::format("{}:10", t0),
                                    fmt::format("{}:U", t0 + 2700),
                                    fmt::format("{}:50", t0 + 3000)};
  ASSERT_EQ(updates, expected);
}

/* A late point fills the row of a missing point; the other rows and the last
 * update of the file are kept, and the next point is accepted. */
TEST_F(rrd_merge_test, late_gauge_fills_its_row) {
  std::vector<std::pair<uint64_t, std::string>> pts;
  for (uint64_t t = t0 + 300; t <= t0 + 7200; t += 300)
    if (t != t0 + 1200)
      pts.emplace_back(t, std::to_string(t - t0));
  _create(Metric_ValueType_GAUGE, pts);
  // Without its point, the row of t0+1200 has the value of the next one.
  ASSERT_EQ(fetch(_path, t0, t0 + 7200)[t0 + 1200], 1500);

  auto res = _merge({{t0 + 1200, 42}});
  ASSERT_EQ(res.merged_points, 1u);

  auto rows = fetch(_path, t0, t0 + 7200);
  ASSERT_NEAR(rows[t0 + 1200], 42, 0.001);
  ASSERT_EQ(rows[t0 + 900], 900);
  ASSERT_EQ(rows[t0 + 1500], 1500);
  ASSERT_EQ(rows[t0 + 7200], 7200);
  ASSERT_EQ(lib::last_update(_path), static_cast<time_t>(t0 + 7200));

  lib l(_dir.path(), 0);
  l.open(_path);
  ASSERT_EQ(l.update(t0 + 7500, "7500").outcome, update_outcome::written);
  ASSERT_EQ(fetch(_path, t0, t0 + 7500)[t0 + 7500], 7500);
}

/* Points with a gap between them: the rows of the gap keep their values. */
TEST_F(rrd_merge_test, points_with_gaps) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 3 * 3600, "1"));

  _merge({{t0 + 600, 5}, {t0 + 900, 6}, {t0 + 2400, 7}});
  auto rows = fetch(_path, t0, t0 + 3 * 3600);
  ASSERT_EQ(rows[t0 + 300], 1);
  ASSERT_EQ(rows[t0 + 600], 5);
  ASSERT_EQ(rows[t0 + 900], 6);
  ASSERT_EQ(rows[t0 + 1200], 1);
  ASSERT_EQ(rows[t0 + 2100], 1);
  ASSERT_EQ(rows[t0 + 2400], 7);
  ASSERT_EQ(rows[t0 + 2700], 1);
}

/* A closed hour is computed again with the merged points. */
TEST_F(rrd_merge_test, hourly_average_includes_merged_points) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 3 * 3600, "0"));

  _merge({{t0 + 600, 120}, {t0 + 900, 120}});
  auto hours = fetch(_path, t0, t0 + 3 * 3600, 3600);
  ASSERT_NEAR(hours[t0 + 3600], 20, 0.001);
  ASSERT_NEAR(hours[t0 + 7200], 0, 0.001);
}

/* The batch is not sorted and has two points at the same time: the last one
 * received wins and the following points are kept. */
TEST_F(rrd_merge_test, unsorted_batch_with_duplicate_time) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 7200, "1"));

  _merge({{t0 + 1500, 8}, {t0 + 900, 2}, {t0 + 1200, 3}, {t0 + 900, 4}});
  auto rows = fetch(_path, t0, t0 + 7200);
  ASSERT_EQ(rows[t0 + 900], 4);
  ASSERT_EQ(rows[t0 + 1200], 3);
  ASSERT_EQ(rows[t0 + 1500], 8);
}

/* COUNTER: the rates of the merged points are right, the first one thanks to
 * the primer, and so is the next rate written directly: the last raw value of
 * the file is kept. */
TEST_F(rrd_merge_test, counter_rates_with_primer) {
  std::vector<std::pair<uint64_t, std::string>> pts;
  uint64_t v = 0;
  for (uint64_t t = t0 + 300; t <= t0 + 7200; t += 300, v += 3000)
    if (t < t0 + 1200 || t > t0 + 2100)
      pts.emplace_back(t, std::to_string(v));
  _create(Metric_ValueType_COUNTER, pts);

  // The missing points, 10 per second each.
  _merge({{t0 + 1200, 9000},
          {t0 + 1500, 12000},
          {t0 + 1800, 15000},
          {t0 + 2100, 18000}},
         Metric_ValueType_COUNTER, retention_point{t0 + 900, 6000});
  auto rows = fetch(_path, t0, t0 + 7200);
  for (uint64_t t = t0 + 1200; t <= t0 + 2100; t += 300)
    ASSERT_NEAR(rows[t], 10, 0.001) << t - t0;

  lib l(_dir.path(), 0);
  l.open(_path);
  ASSERT_EQ(l.update(t0 + 7500, std::to_string(v)).outcome,
            update_outcome::written);
  ASSERT_NEAR(fetch(_path, t0, t0 + 7500)[t0 + 7500], 10, 0.001);
}

/* COUNTER whose points are not exactly one interval apart (jitter of the
 * checks): no rate is lost, the first one thanks to the primer. The hole of
 * the file is longer than the heartbeat: its rows are unknown, an unknown row
 * of the temporary file cannot be hidden by them. */
TEST_F(rrd_merge_test, counter_rates_with_jitter) {
  // 10 per second from t0 + 300.
  auto counter = [](uint64_t t) {
    return static_cast<double>(10 * (t - t0 - 300));
  };
  std::vector<std::pair<uint64_t, std::string>> pts;
  for (uint64_t t = t0 + 300; t <= t0 + 7200; t += 300)
    if (t < t0 + 1200 || t > t0 + 4500)
      pts.emplace_back(t, fmt::format("{}", counter(t)));
  _create(Metric_ValueType_COUNTER, pts);

  _merge({{t0 + 1207, counter(t0 + 1207)},
          {t0 + 1502, counter(t0 + 1502)},
          {t0 + 1811, counter(t0 + 1811)},
          {t0 + 2100, counter(t0 + 2100)}},
         Metric_ValueType_COUNTER,
         retention_point{t0 + 900, counter(t0 + 900)});
  auto rows = fetch(_path, t0, t0 + 7200);
  for (uint64_t t = t0 + 1200; t <= t0 + 2100; t += 300)
    ASSERT_NEAR(rows[t], 10, 0.001) << t - t0;
}

/* Without the file, it is created from the points. */
TEST_F(rrd_merge_test, file_created_from_the_points) {
  auto res = _merge({{t0 + 600, 2}, {t0 + 300, 1}});
  ASSERT_EQ(res.merged_points, 2u);
  auto rows = fetch(_path, t0, t0 + 600);
  ASSERT_EQ(rows[t0 + 300], 1);
  ASSERT_EQ(rows[t0 + 600], 2);
  ASSERT_EQ(lib::last_update(_path), static_cast<time_t>(t0 + 600));
}

/* A point after the last update of the file is written after the merge, a
 * point at it is ignored. */
TEST_F(rrd_merge_test, points_at_and_after_last_update) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 900, "1"));
  auto res = _merge({{t0 + 900, 5}, {t0 + 1200, 9}});
  ASSERT_EQ(res.merged_points, 1u);
  ASSERT_EQ(lib::last_update(_path), static_cast<time_t>(t0 + 1200));
  auto rows = fetch(_path, t0, t0 + 1200);
  ASSERT_EQ(rows[t0 + 900], 1);
  ASSERT_EQ(rows[t0 + 1200], 9);
}

/* The mode of the file is kept by the rename. */
TEST_F(rrd_merge_test, mode_kept) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 3600, "1"));
  ASSERT_EQ(::chmod(_path.c_str(), 0664), 0);
  _merge({{t0 + 1200, 2}});
  struct stat st;
  ASSERT_EQ(::stat(_path.c_str(), &st), 0);
  ASSERT_EQ(st.st_mode & 07777, 0664u);
}

/* A failed merge leaves the file untouched and no temporary file. */
TEST_F(rrd_merge_test, failure_leaves_the_file) {
  _create(Metric_ValueType_GAUGE, _flat(t0 + 3600, "1"));
  ASSERT_THROW(
      _merge({{t0 + 1200, 2}}, Metric_ValueType_GAUGE, std::nullopt,
             [](const std::filesystem::path&) {
               throw com::centreon::exceptions::msg_fmt("flush failed");
             }),
      com::centreon::exceptions::msg_fmt);
  ASSERT_EQ(fetch(_path, t0, t0 + 3600)[t0 + 1200], 1);
  ASSERT_FALSE(std::filesystem::exists(_path.string() + ".tmp"));
  ASSERT_FALSE(std::filesystem::exists(_path.string() + ".to_merge"));
}
