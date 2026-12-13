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

/* A period made of exceptions only, without weekly schedule. The search jumps
 * from one date range occurrence to the next; a range computed for the current
 * month that is already over must not make it skip the next month. */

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

timeperiod make_period(
    const std::vector<std::pair<std::string, std::string>>& directives) {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("exceptions_only");
  proto.set_alias("exceptions_only");
  for (const auto& [key, value] : directives)
    EXPECT_TRUE(cfg::add_timeperiod_directive(proto, key, value));
  return timeperiod(proto);
}
}  // namespace

/* "day 1" is over on February 10th: the next valid time is March 1st, not
 * December 25th. */
TEST(exception_only_period_test, day_of_month_comes_back_next_month) {
  const timeperiod tp =
      make_period({{"day", "1 00:00-24:00"}, {"december", "25 00:00-24:00"}});
  const absl::TimeZone tz = absl::UTCTimeZone();

  EXPECT_EQ(tp.get_next_valid_time(utc(2024, 2, 10, 12), true, tz),
            utc(2024, 3, 1, 0));
  EXPECT_EQ(tp.get_next_valid_time(utc(2024, 12, 2, 12), true, tz),
            utc(2024, 12, 25, 0));
}

/* "day 1 - 15 / 5" is the 1st, 6th and 11th of each month. On February 27th
 * the skip interval gives a start after the end of the range: the next valid
 * time is March 1st, not March 6th. */
TEST(exception_only_period_test, skip_interval_past_the_end_of_the_range) {
  const timeperiod tp = make_period({{"day", "1 - 15 / 5 00:00-24:00"}});
  const absl::TimeZone tz = absl::UTCTimeZone();

  EXPECT_EQ(tp.get_next_valid_time(utc(2024, 2, 27, 12), true, tz),
            utc(2024, 3, 1, 0));
  EXPECT_EQ(tp.get_next_valid_time(utc(2024, 3, 2, 12), true, tz),
            utc(2024, 3, 6, 0));
}

/* "day 20 - 10 / 6" wraps over the end of the month. On January 10th, the
 * occurrence from December 20th is over (the skip interval moves its start
 * past its end) but the one from January 20th is still to come: the search
 * must not jump to the next month. */
TEST(exception_only_period_test, skip_interval_wrapping_over_month_end) {
  const absl::TimeZone tz = absl::UTCTimeZone();

  const timeperiod every_six =
      make_period({{"day", "20 - 10 / 6 12:00-13:00"}});
  EXPECT_EQ(every_six.get_next_valid_time(utc(2026, 1, 10, 6), true, tz),
            utc(2026, 1, 20, 12));

  /* December 25th, 27th... January 4th, then nothing before January 25th. */
  const timeperiod every_two = make_period({{"day", "25 - 5 / 2 00:00-24:00"}});
  EXPECT_EQ(every_two.get_next_valid_time(utc(2026, 1, 5, 12), true, tz),
            utc(2026, 1, 25, 0));
}
