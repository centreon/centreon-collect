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

/* Parsing of timeperiod directives (common/engine_conf/timeperiod_helper):
 * the time ranges, with the cases of broker::time::timerange, the parser BAM
 * used before common/timeperiods, and the exceptions shared by the Engine
 * configuration files and the BAM tables. */

#include <gtest/gtest.h>

#include <absl/time/civil_time.h>
#include <absl/time/time.h>

#include <utility>
#include <vector>

#include "common/engine_conf/timeperiod_helper.hh"
#include "common/timeperiods/timeperiod.hh"

namespace cfg = com::centreon::engine::configuration;

namespace {

using ranges = std::vector<std::pair<uint64_t, uint64_t>>;

/* Parses text and returns its ranges as (start, end) pairs in seconds. */
bool parse(const std::string& text, ranges& result) {
  google::protobuf::RepeatedPtrField<cfg::Timerange> out;
  if (!cfg::parse_timeranges(text, &out))
    return false;
  result.clear();
  for (const cfg::Timerange& tr : out)
    result.emplace_back(tr.range_start(), tr.range_end());
  return true;
}

}  // namespace

/* Blanks, carriage returns and line feeds around the values are accepted. */
TEST(parse_timeranges_test, parse_weird_timeranges) {
  const ranges morning{{28800u, 43200u}};
  const ranges three{{28800u, 43200u}, {32400u, 43200u}, {36000u, 43200u}};
  ranges r;

  for (const char* text :
       {"\r \r08:00\r-12:00\r", "\n\n08:00 - 12:00\r", "08:00 -12:00\r",
        "08:00 - \n12:00\r", "08:00\t-\t12:00\r"}) {
    ASSERT_TRUE(parse(text, r)) << "'" << text << "' should be accepted";
    ASSERT_EQ(r, morning) << "'" << text << "' is 08:00-12:00";
  }

  ASSERT_TRUE(parse("08:00-12:00,09:00-12:00,10:00-12:00", r));
  ASSERT_EQ(r, three);
  ASSERT_TRUE(parse("08:00-12:00 , 09:00-12:00, \r\n 10:00-12:00", r));
  ASSERT_EQ(r, three);
}

TEST(parse_timeranges_test, parse_wrong_timeranges) {
  ranges r;
  for (const char* text :
       {"08:00-12:00abc", "08:00-12:00 abc", "08:00abc-12:00",
        "08:00 abc-12:00", "abc08:00-12:00", "\n   abc08:00-12:00",
        "08abcd:00-12:00", "  :00-12:00", "25:00-26:00", "10:75-11:00",
        "08:00-24:30"})
    ASSERT_FALSE(parse(text, r)) << "'" << text << "' should be refused";
}

TEST(parse_timeranges_test, parse_good_timeranges) {
  ranges r;
  ASSERT_TRUE(parse("08:00-12:00", r));
  ASSERT_EQ(r, (ranges{{28800u, 43200u}}));
  ASSERT_TRUE(parse("13:00-14:00,15:00-17:00", r));
  ASSERT_EQ(r, (ranges{{46800u, 50400u}, {54000u, 61200u}}));
  ASSERT_TRUE(parse("18:00-19:30", r));
  ASSERT_EQ(r, (ranges{{64800u, 70200u}}));
}

/* An empty or blank text is a valid list of time ranges: a weekday without
 * hours, as the day columns of the BAM tables give it. */
TEST(parse_timeranges_test, empty_text_yields_no_range) {
  ranges r{{1u, 2u}};
  ASSERT_TRUE(parse("", r));
  ASSERT_TRUE(r.empty());
  ASSERT_TRUE(parse(" \r\n", r));
  ASSERT_TRUE(r.empty());

  cfg::Timeperiod tp;
  ASSERT_TRUE(cfg::add_timeperiod_directive(tp, "sunday", ""));
  ASSERT_TRUE(tp.timeranges().sunday().empty());
}

/* A failed parse leaves the timeperiod untouched. */
TEST(timeperiod_directive_test, failure_appends_nothing) {
  cfg::Timeperiod tp;
  ASSERT_FALSE(cfg::add_timeperiod_directive(tp, "monday", "08:00-12:00,abc"));
  ASSERT_TRUE(tp.timeranges().monday().empty());
  ASSERT_FALSE(cfg::add_timeperiod_directive(tp, "2009-08-11", "abc"));
  ASSERT_FALSE(cfg::add_timeperiod_directive(tp, "2009-08-11", ""));
  ASSERT_TRUE(tp.exceptions().calendar_date().empty());
}

/* A weekday key followed by an offset is an exception, in a configuration file
 * ("monday 3 09:00-17:00") as in the two columns of a BAM exception. */
TEST(timeperiod_directive_test, weekday_key_can_start_an_exception) {
  cfg::Timeperiod cfg_file;
  ASSERT_TRUE(
      cfg::add_timeperiod_directive(cfg_file, "monday", "3 09:00-17:00"));
  cfg::Timeperiod bam;
  ASSERT_TRUE(cfg::add_timeperiod_directive(bam, "monday 3", "09:00-17:00"));
  ASSERT_TRUE(cfg_file.timeranges().monday().empty());
  ASSERT_EQ(cfg_file.exceptions().week_day_size(), 1);
  ASSERT_EQ(cfg_file.exceptions().week_day(0).DebugString(),
            bam.exceptions().week_day(0).DebugString());
}

namespace {
time_t utc(int y, int m, int d, int hh) {
  return absl::ToTimeT(
      absl::FromCivil(absl::CivilHour(y, m, d, hh), absl::UTCTimeZone()));
}
}  // namespace

/* As in Nagios, "2008-04-01 / 7" is every 7 days from April 1st 2008, with no
 * end; without skip interval, the date is a single day. The notification check
 * is used: the regular one also accepts any time of a period that has no valid
 * time left. */
TEST(timeperiod_directive_test, calendar_date_with_skip_has_no_end) {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("every_week");
  proto.set_alias("every_week");
  ASSERT_TRUE(
      cfg::add_timeperiod_directive(proto, "2008-04-01", "/ 7 00:00-24:00"));
  com::centreon::common::timeperiods::timeperiod tp(proto);
  const absl::TimeZone tz = absl::UTCTimeZone();
  EXPECT_FALSE(
      tp.check_time_against_period_for_notif(utc(2008, 3, 25, 12), tz));
  EXPECT_TRUE(tp.check_time_against_period_for_notif(utc(2008, 4, 1, 12), tz));
  EXPECT_FALSE(tp.check_time_against_period_for_notif(utc(2008, 4, 2, 12), tz));
  EXPECT_TRUE(tp.check_time_against_period_for_notif(utc(2008, 4, 8, 12), tz));
  EXPECT_TRUE(tp.check_time_against_period_for_notif(utc(2009, 3, 31, 12), tz));
  EXPECT_FALSE(tp.check_time_against_period_for_notif(utc(2009, 4, 1, 12), tz));

  cfg::Timeperiod single;
  single.set_timeperiod_name("one_day");
  single.set_alias("one_day");
  ASSERT_TRUE(
      cfg::add_timeperiod_directive(single, "2008-04-01", "00:00-24:00"));
  com::centreon::common::timeperiods::timeperiod one_day(single);
  EXPECT_TRUE(
      one_day.check_time_against_period_for_notif(utc(2008, 4, 1, 12), tz));
  EXPECT_FALSE(
      one_day.check_time_against_period_for_notif(utc(2008, 4, 8, 12), tz));
}

/* The days of a skip interval are counted in civil days: from winter time to
 * summer time, the difference in seconds is one hour short. In Europe/Paris,
 * "2008-01-01 / 7" (Tuesdays) must not make Wednesday July 2nd valid. */
TEST(timeperiod_directive_test, skip_interval_counts_days_across_dst) {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("every_week");
  proto.set_alias("every_week");
  ASSERT_TRUE(
      cfg::add_timeperiod_directive(proto, "2008-01-01", "/ 7 00:00-24:00"));
  com::centreon::common::timeperiods::timeperiod tp(proto);
  absl::TimeZone tz;
  ASSERT_TRUE(absl::LoadTimeZone("Europe/Paris", &tz));
  auto paris = [&tz](int m, int d) {
    return absl::ToTimeT(absl::FromCivil(absl::CivilHour(2008, m, d, 12), tz));
  };
  EXPECT_TRUE(tp.check_time_against_period_for_notif(paris(7, 1), tz));
  EXPECT_FALSE(tp.check_time_against_period_for_notif(paris(7, 2), tz));
  EXPECT_FALSE(tp.check_time_against_period_for_notif(paris(7, 7), tz));
  EXPECT_TRUE(tp.check_time_against_period_for_notif(paris(7, 8), tz));
  EXPECT_EQ(tp.get_next_valid_time(paris(7, 2), true, tz),
            absl::ToTimeT(absl::FromCivil(absl::CivilDay(2008, 7, 8), tz)));
}
