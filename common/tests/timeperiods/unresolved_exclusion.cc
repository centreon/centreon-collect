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

/* An exclusion that resolve() cannot find is ignored. Engine refuses such a
 * configuration, but BAM keeps the timeperiod and computes with it. */

#include <gtest/gtest.h>

#include <absl/container/flat_hash_map.h>
#include <absl/time/civil_time.h>
#include <absl/time/time.h>

#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/engine_conf/timeperiod_helper.hh"
#include "common/timeperiods/timeperiod.hh"

namespace cfg = com::centreon::engine::configuration;
using com::centreon::common::timeperiods::timeperiod;

namespace {
using timeperiod_map =
    absl::flat_hash_map<std::string, std::shared_ptr<timeperiod>>;

time_t utc(int y, int m, int d, int hh) {
  return absl::ToTimeT(
      absl::FromCivil(absl::CivilHour(y, m, d, hh), absl::UTCTimeZone()));
}
}  // namespace

TEST(unresolved_exclusion_test, is_ignored) {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("work_hours");
  proto.set_alias("work_hours");
  for (const char* day :
       {"monday", "tuesday", "wednesday", "thursday", "friday"})
    ASSERT_TRUE(cfg::add_timeperiod_directive(proto, day, "09:00-17:00"));
  proto.mutable_exclude()->add_data("missing");
  auto tp = std::make_shared<timeperiod>(proto);

  timeperiod_map all{{tp->get_name(), tp}};
  uint32_t warnings = 0, errors = 0;
  EXPECT_THROW(tp->resolve(proto.exclude().data(), all, warnings, errors),
               com::centreon::exceptions::msg_fmt);
  EXPECT_EQ(errors, 1u);

  /* 2024-01-01 is a Monday. */
  const absl::TimeZone tz = absl::UTCTimeZone();
  EXPECT_EQ(tp->get_next_valid_time(utc(2024, 1, 1, 6), true, tz),
            utc(2024, 1, 1, 9));
  EXPECT_EQ(tp->get_next_invalid_time(utc(2024, 1, 1, 10), true, tz),
            utc(2024, 1, 1, 17));
  EXPECT_EQ(tp->duration_intersect(utc(2024, 1, 1, 0), utc(2024, 1, 2, 0), tz),
            8u * 3600u);
}

/* A reload removes the excluded period: the pointer resolve() saved before
 * must not survive, the exclusion is ignored. */
TEST(unresolved_exclusion_test, removed_period_is_forgotten) {
  cfg::Timeperiod proto;
  proto.set_timeperiod_name("always");
  proto.set_alias("always");
  for (const char* day : {"monday", "tuesday", "wednesday", "thursday",
                          "friday", "saturday", "sunday"})
    ASSERT_TRUE(cfg::add_timeperiod_directive(proto, day, "00:00-24:00"));
  proto.mutable_exclude()->add_data("night");
  auto tp = std::make_shared<timeperiod>(proto);

  cfg::Timeperiod night_proto;
  night_proto.set_timeperiod_name("night");
  night_proto.set_alias("night");
  ASSERT_TRUE(
      cfg::add_timeperiod_directive(night_proto, "monday", "00:00-06:00"));
  auto night = std::make_shared<timeperiod>(night_proto);

  timeperiod_map all{{tp->get_name(), tp}, {night->get_name(), night}};
  uint32_t warnings = 0, errors = 0;
  tp->resolve(proto.exclude().data(), all, warnings, errors);
  EXPECT_EQ(errors, 0u);

  /* 2024-01-01 is a Monday. */
  const absl::TimeZone tz = absl::UTCTimeZone();
  EXPECT_EQ(tp->get_next_valid_time(utc(2024, 1, 1, 1), true, tz),
            utc(2024, 1, 1, 6));

  all.erase(night->get_name());
  night.reset();
  EXPECT_THROW(tp->resolve(proto.exclude().data(), all, warnings, errors),
               com::centreon::exceptions::msg_fmt);
  EXPECT_TRUE(tp->get_exclusions().empty());
  EXPECT_EQ(tp->get_next_valid_time(utc(2024, 1, 1, 1), true, tz),
            utc(2024, 1, 1, 1));
}
