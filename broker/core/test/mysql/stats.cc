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

#include "com/centreon/broker/sql/stats.hh"

#include <errmsg.h>
#include <gtest/gtest.h>
#include <mysqld_error.h>

using namespace com::centreon::broker::sql;

TEST(sql_stats_test, durations_fall_in_their_bucket) {
  stats::duration_histogram h;
  h.add(0.001);  // first bucket
  h.add(0.005);  // on the bound: first bucket
  h.add(0.3);    // ]0.25, 0.5]
  h.add(60);     // above the last bound
  const auto& counts = h.counts();
  EXPECT_EQ(counts.size(), stats::duration_histogram::bounds.size() + 1);
  EXPECT_EQ(counts[0], 2u);
  EXPECT_EQ(counts[6], 1u);
  EXPECT_EQ(counts.back(), 1u);
  EXPECT_EQ(h.count(), 4u);
  EXPECT_DOUBLE_EQ(h.sum(), 0.001 + 0.005 + 0.3 + 60);
}

TEST(sql_stats_test, errors_are_counted_by_type) {
  EXPECT_EQ(stats::error_type_of(CR_SERVER_LOST), stats::connection_lost);
  EXPECT_EQ(stats::error_type_of(CR_SERVER_GONE_ERROR), stats::connection_lost);
  EXPECT_EQ(stats::error_type_of(ER_LOCK_DEADLOCK), stats::deadlock);
  EXPECT_EQ(stats::error_type_of(ER_LOCK_WAIT_TIMEOUT), stats::timeout);
  EXPECT_EQ(stats::error_type_of(ER_DUP_ENTRY), stats::other);

  stats s;
  s.count_error(ER_LOCK_DEADLOCK);
  s.count_error(ER_LOCK_DEADLOCK);
  s.count_error(CR_SERVER_LOST);
  EXPECT_EQ(s.errors()[stats::deadlock], 2u);
  EXPECT_EQ(s.errors()[stats::connection_lost], 1u);
  EXPECT_EQ(s.errors()[stats::timeout], 0u);
  EXPECT_STREQ(stats::error_type_name(stats::connection_lost),
               "connection_lost");
}

TEST(sql_stats_test, spans_fill_the_histograms) {
  stats s;
  { stats::query_span q(&s, "SELECT 1"); }
  { stats::stmt_span st(&s, 1, "INSERT INTO t VALUES (?)"); }
  EXPECT_EQ(s.query_histogram().count(), 1u)
      << "every query counts, even under a millisecond";
  EXPECT_EQ(s.stmt_histogram().count(), 1u);
}
