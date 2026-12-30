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

#include "com/centreon/broker/rrd/output.hh"

#include <gtest/gtest.h>

#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/rrd/internal.hh"

using namespace com::centreon::broker;

class rrd_output_test : public ::testing::Test {
 protected:
  const std::filesystem::path _dir =
      std::filesystem::temp_directory_path() / "broker_rrd_output_test";

  void SetUp() override {
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    std::filesystem::remove_all(_dir);
    std::filesystem::create_directories(_dir / "metrics");
    std::filesystem::create_directories(_dir / "status");
  }

  void TearDown() override {
    config::applier::deinit();
    std::filesystem::remove_all(_dir);
  }

  static std::shared_ptr<storage::pb_metric> metric(uint64_t id, time_t t) {
    auto retval = std::make_shared<storage::pb_metric>();
    auto& m = retval->mut_obj();
    m.set_metric_id(id);
    m.set_rrd_len(86400);
    m.set_interval(60);
    m.set_time(t);
    m.set_value(12.5);
    return retval;
  }
};

TEST_F(rrd_output_test, statistics_count_updates_and_pending_rebuilds) {
  rrd::output<rrd::lib> out((_dir / "metrics/").string(),
                            (_dir / "status/").string(), 16, true);
  constexpr time_t t = 1'700'000'000;
  nlohmann::json tree;
  out.statistics(tree);
  EXPECT_EQ(tree["rrd_updates"], 0u);
  EXPECT_EQ(tree["rrd_rebuilds_pending"], 0u);

  out.write(metric(1, t));
  out.write(metric(1, t + 60));
  auto status = std::make_shared<storage::pb_status>();
  status->mut_obj().set_index_id(7);
  status->mut_obj().set_rrd_len(86400);
  status->mut_obj().set_interval(60);
  status->mut_obj().set_time(t);
  out.write(status);
  out.statistics(tree);
  EXPECT_EQ(tree["rrd_updates"], 3u) << "two metric values and one status";

  auto rebuild = std::make_shared<storage::pb_rebuild_message>();
  rebuild->mut_obj().set_state(RebuildMessage_State_START);
  (*rebuild->mut_obj().mutable_metric_to_index_id())[1] = 7;
  out.write(rebuild);
  out.write(metric(1, t + 120));
  out.statistics(tree);
  EXPECT_EQ(tree["rrd_rebuilds_pending"], 2u) << "a metric file, a status file";
  EXPECT_EQ(tree["rrd_updates"], 3u) << "the value waits for the rebuild";

  rebuild->mut_obj().set_state(RebuildMessage_State_END);
  out.write(rebuild);
  out.statistics(tree);
  EXPECT_EQ(tree["rrd_rebuilds_pending"], 0u);
  EXPECT_EQ(tree["rrd_updates"], 4u) << "the waiting value is written";
}
