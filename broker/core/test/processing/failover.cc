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

#include "com/centreon/broker/processing/failover.hh"

#include <gtest/gtest.h>

#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/exceptions/shutdown.hh"
#include "com/centreon/broker/io/raw.hh"
#include "com/centreon/broker/multiplexing/engine.hh"
#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::processing;
using com::centreon::exceptions::msg_fmt;

namespace {

/* Failures left to the endpoint and to its streams. */
struct failures {
  std::atomic_int open{0};
  std::atomic_int write{0};
};

class failing_stream : public io::stream {
  const std::shared_ptr<failures> _failures;

 public:
  failing_stream(const std::shared_ptr<failures>& f)
      : io::stream("failing_stream"), _failures(f) {}
  bool read(std::shared_ptr<io::data>& d, time_t) override {
    d.reset();
    throw exceptions::shutdown("write only");
  }
  int32_t write(const std::shared_ptr<io::data>&) override {
    if (_failures->write > 0) {
      --_failures->write;
      throw msg_fmt("write refused by the test");
    }
    return 1;
  }
  int32_t stop() override { return 0; }
};

class failing_endpoint : public io::endpoint {
  const std::shared_ptr<failures> _failures;

 public:
  failing_endpoint(const std::shared_ptr<failures>& f)
      : io::endpoint(false,
                     {},
                     multiplexing::muxer_filter(
                         multiplexing::muxer_filter::zero_init())),
        _failures(f) {}
  std::shared_ptr<io::stream> open() override {
    if (_failures->open > 0) {
      --_failures->open;
      throw msg_fmt("open refused by the test");
    }
    return std::make_shared<failing_stream>(_failures);
  }
};

class processing_failover_test : public ::testing::Test {
 protected:
  std::shared_ptr<failures> _failures = std::make_shared<failures>();
  std::shared_ptr<multiplexing::muxer> _muxer;
  std::unique_ptr<failover> _failover;

  void SetUp() override {
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    multiplexing::muxer_filter all;
    _muxer = multiplexing::muxer::create(
        "failover-test", multiplexing::engine::instance_ptr(), all, all);
    config::endpoint cfg(config::endpoint::output);
    cfg.name = "failover-test";
    _failover = std::make_unique<failover>(
        std::make_shared<failing_endpoint>(_failures), _muxer, cfg);
    _failover->set_retry_interval(0);
  }

  void TearDown() override {
    _failover.reset();
    _muxer->remove_queue_files();
    _muxer.reset();
    config::applier::deinit();
  }

  /* Start the failover with two events to write, and return its statistics once
   * they are written, or after 10 s. */
  nlohmann::json run() {
    _muxer->publish({std::make_shared<io::raw>(), std::make_shared<io::raw>()});
    _failover->start();
    nlohmann::json tree;
    for (int i = 0; i < 500; ++i) {
      tree.clear();
      _failover->stats(tree);
      if (tree["events_written"].get<uint64_t>() >= 2)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    _failover->exit();
    return tree;
  }
};

}  // namespace

TEST_F(processing_failover_test, failed_opening_is_an_error) {
  _failures->open = 1;
  const auto tree = run();
  EXPECT_EQ(tree["errors"], 1u);
  EXPECT_EQ(tree["events_written"], 2u);
  EXPECT_EQ(tree["events_read"], 0u);
}

TEST_F(processing_failover_test, failed_write_is_an_error_not_a_written_event) {
  _failures->write = 1;
  const auto tree = run();
  EXPECT_EQ(tree["errors"], 1u);
  EXPECT_EQ(tree["events_written"], 2u)
      << "the refused event counts once, when it is written again";
}
