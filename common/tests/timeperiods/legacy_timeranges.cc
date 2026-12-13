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

/* Parsing of the timerange text BAM reads from its database ("08:00-12:00,
 * 13:00-17:00"). These cases come from the tests of broker::time::timerange,
 * the parser BAM used before common/timeperiods. */

#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "common/engine_conf/timeperiod_legacy.hh"

namespace cfg = com::centreon::engine::configuration;

namespace {

using ranges = std::vector<std::pair<uint64_t, uint64_t>>;

/* Parses text and returns its ranges as (start, end) pairs in seconds. */
bool parse(const std::string& text, ranges& result) {
  google::protobuf::RepeatedPtrField<cfg::Timerange> out;
  if (!cfg::legacy_build_timeranges(text, &out))
    return false;
  result.clear();
  for (const cfg::Timerange& tr : out)
    result.emplace_back(tr.range_start(), tr.range_end());
  return true;
}

}  // namespace

/* Blanks, carriage returns and line feeds around the values are accepted. */
TEST(timeperiod_legacy_test, parse_weird_timeranges) {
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

TEST(timeperiod_legacy_test, parse_wrong_timeranges) {
  ranges r;
  for (const char* text :
       {"08:00-12:00abc", "08:00-12:00 abc", "08:00abc-12:00",
        "08:00 abc-12:00", "abc08:00-12:00", "\n   abc08:00-12:00",
        "08abcd:00-12:00", "  :00-12:00"})
    ASSERT_FALSE(parse(text, r)) << "'" << text << "' should be refused";
}

TEST(timeperiod_legacy_test, parse_good_timeranges) {
  ranges r;
  ASSERT_TRUE(parse("08:00-12:00", r));
  ASSERT_EQ(r, (ranges{{28800u, 43200u}}));
  ASSERT_TRUE(parse("13:00-14:00,15:00-17:00", r));
  ASSERT_EQ(r, (ranges{{46800u, 50400u}, {54000u, 61200u}}));
  ASSERT_TRUE(parse("18:00-19:30", r));
  ASSERT_EQ(r, (ranges{{64800u, 70200u}}));
}
