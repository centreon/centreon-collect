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
 */

/* An empty time range (00:00-00:00) holds no valid time. As an exception, it
 * is the usual way to declare a holiday: the whole day is invalid. */

#include <gtest/gtest.h>

#include <absl/time/civil_time.h>
#include <absl/time/time.h>

#include "common/engine_conf/timeperiod_helper.hh"
#include "common/timeperiods/timeperiod.hh"

namespace cfg = com::centreon::engine::configuration;
using com::centreon::common::timeperiods::timeperiod;

namespace {
time_t utc(int y, int m, int d, int hh) {
  return absl::ToTimeT(
      absl::FromCivil(absl::CivilHour(y, m, d, hh), absl::UTCTimeZone()));
}

/* Mondays and tuesdays from 9:00 to 17:00, January 2nd off. In 2024,
 * January 1st is a Monday and January 2nd a Tuesday. */
cfg::Timeperiod work_days_with_holiday() {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("work_days");
  proto.set_alias("work_days");
  EXPECT_TRUE(cfg::add_timeperiod_directive(proto, "monday", "09:00-17:00"));
  EXPECT_TRUE(cfg::add_timeperiod_directive(proto, "tuesday", "09:00-17:00"));
  EXPECT_TRUE(cfg::add_timeperiod_directive(proto, "january", "2 00:00-00:00"));
  return proto;
}
}  // namespace

/* The holiday is skipped: its midnight is not a valid time. */
TEST(empty_timerange_test, holiday_has_no_valid_time) {
  const timeperiod tp(work_days_with_holiday());
  const absl::TimeZone tz = absl::UTCTimeZone();

  EXPECT_FALSE(tp.check_time_against_period_for_notif(utc(2024, 1, 2, 0), tz));
  EXPECT_FALSE(tp.check_time_against_period_for_notif(utc(2024, 1, 2, 12), tz));
  EXPECT_EQ(tp.get_next_valid_time(utc(2024, 1, 1, 20), true, tz),
            utc(2024, 1, 8, 9));
}

/* duration_intersect used to loop for ever on the holiday's midnight. */
TEST(empty_timerange_test, duration_intersect_skips_holiday) {
  const timeperiod tp(work_days_with_holiday());
  const absl::TimeZone tz = absl::UTCTimeZone();

  EXPECT_EQ(tp.duration_intersect(utc(2024, 1, 1, 0), utc(2024, 1, 3, 0), tz),
            8u * 3600u);
  EXPECT_EQ(tp.duration_intersect(utc(2024, 1, 1, 0), utc(2024, 1, 10, 0), tz),
            3u * 8u * 3600u);
}
