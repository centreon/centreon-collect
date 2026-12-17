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

/* The searches assume exclusions without cycle:
 * check_cycle_or_clear_exclusions() finds a timeperiod that excludes itself
 * and clears its exclusions. */

#include <gtest/gtest.h>

#include <absl/container/flat_hash_map.h>

#include "common/engine_conf/timeperiod_helper.hh"
#include "common/timeperiods/timeperiod.hh"

namespace cfg = com::centreon::engine::configuration;
using com::centreon::common::timeperiods::timeperiod;

namespace {
using timeperiod_map =
    absl::flat_hash_map<std::string, std::shared_ptr<timeperiod>>;

/* Builds the timeperiods named in excluded, each one excluding the names
 * listed for it, and resolves them all. */
timeperiod_map build(
    const std::vector<std::pair<std::string, std::vector<std::string>>>&
        excluded) {
  timeperiod_map all;
  for (const auto& [name, _] : excluded) {
    cfg::Timeperiod proto;
    proto.set_timeperiod_name(name);
    proto.set_alias(name);
    all.emplace(name, std::make_shared<timeperiod>(proto));
  }
  uint32_t warnings = 0, errors = 0;
  for (const auto& [name, exclusions] : excluded)
    all.at(name)->resolve(exclusions, all, warnings, errors);
  return all;
}
}  // namespace

/* Given a timeperiod excluding itself,
 * when it is checked,
 * then the check fails and its exclusions are cleared. */
TEST(exclusion_cycle_test, self_exclusion_is_cleared) {
  timeperiod_map all = build({{"a", {"a"}}});
  EXPECT_FALSE(all.at("a")->check_cycle_or_clear_exclusions());
  EXPECT_TRUE(all.at("a")->get_exclusions().empty());
}

/* Given "a" excluding "b" and "b" excluding "a",
 * when "a" then "b" are checked,
 * then only "a" fails: clearing its exclusions breaks the cycle. */
TEST(exclusion_cycle_test, two_periods_cycle_is_cleared_once) {
  timeperiod_map all = build({{"a", {"b"}}, {"b", {"a"}}});
  EXPECT_FALSE(all.at("a")->check_cycle_or_clear_exclusions());
  EXPECT_TRUE(all.at("b")->check_cycle_or_clear_exclusions());
  EXPECT_TRUE(all.at("a")->get_exclusions().empty());
  EXPECT_EQ(all.at("b")->get_exclusions().size(), 1u);
}

/* Given "a" excluding "b" and "c", both excluding "d" (a diamond),
 * when they are checked,
 * then none fails: reaching "d" twice is not a cycle. */
TEST(exclusion_cycle_test, diamond_is_accepted) {
  timeperiod_map all =
      build({{"a", {"b", "c"}}, {"b", {"d"}}, {"c", {"d"}}, {"d", {}}});
  for (auto& [_, tp] : all)
    EXPECT_TRUE(tp->check_cycle_or_clear_exclusions());
  EXPECT_EQ(all.at("a")->get_exclusions().size(), 2u);
}

/* Given "a" excluding "b", and "b" and "c" excluding each other,
 * when "a" is checked,
 * then it is accepted: it excludes a cycle but is not part of it. */
TEST(exclusion_cycle_test, period_excluding_a_cycle_is_accepted) {
  timeperiod_map all = build({{"a", {"b"}}, {"b", {"c"}}, {"c", {"b"}}});
  EXPECT_TRUE(all.at("a")->check_cycle_or_clear_exclusions());
  EXPECT_EQ(all.at("a")->get_exclusions().size(), 1u);
}
