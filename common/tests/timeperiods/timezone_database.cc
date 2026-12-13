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

/* The timeperiods compute local times with absl, which reads the IANA
 * timezone database of the system instead of asking the C library. Without
 * that database, absl silently falls back to UTC and every period is
 * evaluated at the wrong local time. These tests check the database is there
 * and agrees with the C library. They do not depend on the timezone of the
 * host: a host without the database fails them even when it runs in UTC.
 * Windows has no such database, which is why the agent keeps its own
 * implementation. */

#include <gtest/gtest.h>

#include <ctime>

#include "absl/time/civil_time.h"
#include "absl/time/time.h"

TEST(timezone_database_test, named_zone_available) {
  absl::TimeZone paris;
  ASSERT_TRUE(absl::LoadTimeZone("Europe/Paris", &paris))
      << "the timezone database cannot be read";
  const absl::TimeZone utc = absl::UTCTimeZone();
  EXPECT_EQ(
      paris.At(absl::FromCivil(absl::CivilSecond(2030, 1, 15, 12, 0, 0), utc))
          .offset,
      3600);
  EXPECT_EQ(
      paris.At(absl::FromCivil(absl::CivilSecond(2030, 7, 15, 12, 0, 0), utc))
          .offset,
      7200);
}

/* The local timezone seen by absl is the one of the C library. */
TEST(timezone_database_test, local_zone_matches_c_library) {
  /* localtime_r() does not read TZ again by itself. */
  tzset();
  const time_t now = time(nullptr);
  struct tm local;
  localtime_r(&now, &local);
  EXPECT_EQ(absl::LocalTimeZone().At(absl::FromTimeT(now)).offset,
            local.tm_gmtoff);
}
