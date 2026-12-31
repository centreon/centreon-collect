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

#include "com/centreon/broker/stats/center.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker;

TEST(stats_center_test, sql_connection_keeps_its_id) {
  stats::center center;
  const time_t before = std::time(nullptr);
  SqlConnectionStats* first = center.add_connection();
  SqlConnectionStats* second = center.add_connection();
  SqlConnectionStats* third = center.add_connection();
  EXPECT_EQ(first->id(), 0u);
  EXPECT_EQ(second->id(), 1u);
  EXPECT_EQ(third->id(), 2u);
  EXPECT_GE(first->created_at(), before);

  center.remove_connection(second);
  SqlManagerStats stats;
  center.get_sql_manager_stats(&stats);
  ASSERT_EQ(stats.connections_size(), 2);
  EXPECT_EQ(stats.connections(1).id(), 2u)
      << "removing a connection does not rename the others";

  EXPECT_EQ(center.add_connection()->id(), 1u) << "the smallest free id";
}
