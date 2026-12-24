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

#include "com/centreon/broker/processing/stat_visitable.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker::processing;

namespace {
class counted : public stat_visitable {
  const std::string _filters;

 protected:
  uint32_t _get_queued_events() const override { return 0; }
  const std::string& _get_read_filters() const override { return _filters; }
  const std::string& _get_write_filters() const override { return _filters; }

 public:
  counted() : stat_visitable("counted") {}
};
}  // namespace

TEST(stat_visitable_test, events_and_errors_are_counted) {
  counted c;
  c.count_read(3);
  c.count_written(10);
  c.count_written(0);
  c.count_error();

  nlohmann::json tree;
  c.stats(tree);
  EXPECT_EQ(tree["events_read"], 3u);
  EXPECT_EQ(tree["events_written"], 10u);
  EXPECT_EQ(tree["errors"], 1u);
  EXPECT_GT(tree["created_at"].get<double>(), 0);
  EXPECT_GT(tree["last_event_at"].get<double>(), 0)
      << "counting an event ticks the processing speed";
}
