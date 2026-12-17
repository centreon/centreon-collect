/**
 * Copyright 2026 Centreon (https://www.centreon.com/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 *
 */

#include <gtest/gtest.h>

#include "com/centreon/engine/configuration/applier/globals.hh"
#include "com/centreon/engine/configuration/applier/timeperiod.hh"
#include "com/centreon/engine/globals.hh"
#include "common/engine_conf/message_helper.hh"
#include "common/engine_conf/timeperiod_helper.hh"
#include "helper.hh"

using namespace com::centreon::engine;

namespace {
/* A time period whose name contains '$', declared illegal in SetUp(). */
class applier_timeperiod_test : public ::testing::Test {
 protected:
  void SetUp() override {
    init_config_state();
    pb_config.set_illegal_object_chars("$");
    configuration::applier::globals::instance().apply(pb_config);
  }

  /* applier::state::clear() also clears the globals and the time periods. */
  void TearDown() override { deinit_config_state(); }

  configuration::Timeperiod new_timeperiod(const std::string& name) const {
    configuration::Timeperiod tp;
    configuration::timeperiod_helper helper(&tp);
    tp.set_timeperiod_name(name);
    tp.set_alias(name);
    return tp;
  }

  configuration::Timeperiod illegal_timeperiod() const {
    return new_timeperiod("work$hours");
  }
};
}  // namespace

/* Given '$' declared as an illegal object character,
 * when a time period named "work$hours" is resolved,
 * then it throws, so that a reload is refused, and one error is counted. */
TEST_F(applier_timeperiod_test, illegal_name_is_refused) {
  configuration::Timeperiod tp = illegal_timeperiod();
  configuration::applier::timeperiod aplyr;
  aplyr.add_object(tp);

  configuration::error_cnt err;
  EXPECT_THROW(aplyr.resolve_object(tp, err), std::exception);
  EXPECT_EQ(err.config_errors, 1u);
}

/* Given a time period with an illegal name that also excludes an unknown
 * period, when it is resolved, then both problems are counted before it
 * throws, so that a configuration check reports them together. */
TEST_F(applier_timeperiod_test, illegal_name_and_missing_exclusion_counted) {
  configuration::Timeperiod tp = illegal_timeperiod();
  tp.mutable_exclude()->add_data("unknown");
  configuration::applier::timeperiod aplyr;
  aplyr.add_object(tp);

  configuration::error_cnt err;
  EXPECT_THROW(aplyr.resolve_object(tp, err), std::exception);
  EXPECT_EQ(err.config_errors, 2u);
}

/* Given a time period "work" excluding "holidays" and "night",
 * when it is resolved,
 * then its exclusions are those two live time periods, in that order. */
TEST_F(applier_timeperiod_test, exclusions_are_linked_by_name) {
  configuration::applier::timeperiod aplyr;
  configuration::Timeperiod work = new_timeperiod("work");
  work.mutable_exclude()->add_data("holidays");
  work.mutable_exclude()->add_data("night");
  aplyr.add_object(new_timeperiod("holidays"));
  aplyr.add_object(new_timeperiod("night"));
  aplyr.add_object(work);

  configuration::error_cnt err;
  aplyr.resolve_object(work, err);
  EXPECT_EQ(err.config_errors, 0u);

  const auto& exclusions =
      com::centreon::engine::timeperiods.at("work")->get_exclusions();
  ASSERT_EQ(exclusions.size(), 2u);
  EXPECT_EQ(exclusions[0],
            com::centreon::engine::timeperiods.at("holidays").get());
  EXPECT_EQ(exclusions[1],
            com::centreon::engine::timeperiods.at("night").get());
}

/* Given "work" excluding "night" and "night" excluding "work",
 * when all the time periods are resolved and their exclusions checked,
 * then the check throws, so that a reload is refused, one error is counted
 * and the time period found in the cycle has its exclusions cleared. */
TEST_F(applier_timeperiod_test, exclusion_cycle_is_refused) {
  configuration::applier::timeperiod aplyr;
  configuration::Timeperiod work = new_timeperiod("work");
  work.mutable_exclude()->add_data("night");
  configuration::Timeperiod night = new_timeperiod("night");
  night.mutable_exclude()->add_data("work");
  aplyr.add_object(work);
  aplyr.add_object(night);

  configuration::error_cnt err;
  aplyr.resolve_object(work, err);
  aplyr.resolve_object(night, err);
  ASSERT_EQ(err.config_errors, 0u);

  EXPECT_THROW(
      configuration::applier::timeperiod::check_cycles_or_clear_exclusions(err),
      std::exception);
  EXPECT_EQ(err.config_errors, 1u);
  EXPECT_TRUE(
      com::centreon::engine::timeperiods.at("work")->get_exclusions().empty() ||
      com::centreon::engine::timeperiods.at("night")->get_exclusions().empty());
}
