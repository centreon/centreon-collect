/**
 * Copyright 2020-2024 Centreon (https://www.centreon.com/)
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
 *
 */

#include "com/centreon/broker/processing/feeder.hh"
#include <gtest/gtest.h>
#include <thread>
#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/file/disk_accessor.hh"
#include "com/centreon/broker/io/events.hh"
#include "com/centreon/broker/io/protocols.hh"
#include "com/centreon/broker/io/raw.hh"
#include "com/centreon/broker/multiplexing/engine.hh"
#include "com/centreon/broker/multiplexing/muxer_filter.hh"
#include "com/centreon/broker/stats/center.hh"
#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::processing;

class TestStream : public io::stream {
 public:
  TestStream() : io::stream("TestStream") {}
  bool read(std::shared_ptr<io::data>&, time_t) override { return true; }

  int32_t write(std::shared_ptr<io::data> const&) override { return 1; }
  int32_t stop() override { return 0; }
};

/* Gives three events, then nothing. */
class ThreeEventsStream : public io::stream {
  int _left = 3;

 public:
  ThreeEventsStream() : io::stream("ThreeEventsStream") {}
  bool read(std::shared_ptr<io::data>& d, time_t) override {
    if (_left > 0) {
      --_left;
      d = std::make_shared<io::raw>();
    } else
      d.reset();
    return _left >= 0 && d;
  }
  int32_t write(std::shared_ptr<io::data> const&) override { return 1; }
  int32_t stop() override { return 0; }
};

/* Has nothing to read, then fails to read once fail_read is set; fails to write
 * after two events. */
class FailingStream : public io::stream {
  int _writes_left = 2;

 public:
  std::atomic_bool fail_read{false};

  FailingStream() : io::stream("FailingStream") {}
  bool read(std::shared_ptr<io::data>& d, time_t) override {
    d.reset();
    if (fail_read)
      throw com::centreon::exceptions::msg_fmt("read refused by the test");
    return false;
  }
  int32_t write(std::shared_ptr<io::data> const&) override {
    if (_writes_left-- <= 0)
      throw com::centreon::exceptions::msg_fmt("write refused by the test");
    return 1;
  }
  int32_t stop() override { return 0; }
};

class TestFeeder : public ::testing::Test {
 protected:
  std::shared_ptr<feeder> _feeder;

 public:
  void SetUp() override {
    config::applier::state::load(
        std::make_unique<config::applier::broker_state>());
    file::disk_accessor::load(10000);
    multiplexing::engine::load();
    io::protocols::load();
    io::events::load();

    std::shared_ptr<io::stream> client(new TestStream);
    multiplexing::muxer_filter read_filters;
    multiplexing::muxer_filter write_filters;
    _feeder =
        feeder::create("test-feeder", multiplexing::engine::instance_ptr(),
                       client, read_filters, write_filters);
  }

  void TearDown() override {
    _feeder->stop();
    // The timer handlers pending on the pool threads also own the feeder: wait
    // for its destruction so that the next test does not reuse its muxer.
    std::weak_ptr<feeder> alive = _feeder;
    _feeder.reset();
    for (int i = 0; i < 500 && !alive.expired(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_TRUE(alive.expired());
    multiplexing::engine::unload();
    config::applier::state::unload();
    io::events::unload();
    io::protocols::unload();
    file::disk_accessor::unload();
  }
};

TEST_F(TestFeeder, ImmediateStartExit) {
  ASSERT_NO_THROW(_feeder->stop());
}

TEST_F(TestFeeder, isFinished) {
  // It began
  ASSERT_FALSE(_feeder->is_finished());
  nlohmann::json tree;
  _feeder->stats(tree);
  ASSERT_EQ(tree["state"].get<std::string>(), "connected");
}

TEST_F(TestFeeder, eventsReadAreCounted) {
  multiplexing::muxer_filter filters;
  std::shared_ptr<io::stream> client = std::make_shared<ThreeEventsStream>();
  auto f =
      feeder::create("counting-feeder", multiplexing::engine::instance_ptr(),
                     client, filters, filters);
  nlohmann::json tree;
  for (int i = 0; i < 100; ++i) {
    tree.clear();
    f->stats(tree);
    if (tree["events_read"].get<uint64_t>() >= 3)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  f->stop();
  std::weak_ptr<feeder> alive = f;
  f.reset();
  for (int i = 0; i < 500 && !alive.expired(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_EQ(tree["events_read"].get<uint64_t>(), 3u);
}

TEST_F(TestFeeder, failuresAreCountedAsErrors) {
  multiplexing::muxer_filter filters;
  auto stream = std::make_shared<FailingStream>();
  std::shared_ptr<io::stream> client = stream;
  auto f =
      feeder::create("failing-feeder", multiplexing::engine::instance_ptr(),
                     client, filters, filters);

  EXPECT_EQ(
      f->on_events({std::make_shared<io::raw>(), std::make_shared<io::raw>(),
                    std::make_shared<io::raw>()}),
      2u);
  nlohmann::json tree;
  f->stats(tree);
  EXPECT_EQ(tree["events_written"], 2u) << "the refused event is not written";
  EXPECT_EQ(tree["errors"], 1u);

  stream->fail_read = true;
  for (int i = 0; i < 500 && !f->is_finished(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  tree.clear();
  f->stats(tree);
  EXPECT_EQ(tree["errors"], 2u);
  EXPECT_EQ(tree["events_read"], 0u);

  f->stop();
  std::weak_ptr<feeder> alive = f;
  f.reset();
  for (int i = 0; i < 500 && !alive.expired(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}
