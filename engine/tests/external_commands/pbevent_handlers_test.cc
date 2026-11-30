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

#include <gtest/gtest.h>

#include "com/centreon/engine/commands/commands.hh"
#include "com/centreon/engine/commands/otel_interface.hh"
#include "com/centreon/engine/globals.hh"
#include "helper.hh"

using namespace com::centreon::engine;

namespace {
/**
 * @brief opentelemetry module stub: enable_event_handler() only records its
 * calls, as when the request is sent to the connected agents
 */
class fake_open_telemetry : public commands::otel::open_telemetry_base {
 public:
  std::vector<bool> enable_calls;

  static std::shared_ptr<fake_open_telemetry> load() {
    auto ret = std::make_shared<fake_open_telemetry>();
    _instance = ret;
    return ret;
  }
  static void unload() { _instance.reset(); }

  std::shared_ptr<commands::otel::host_serv_extractor> create_extractor(
      const std::string&,
      const commands::otel::host_serv_list::pointer&) override {
    return nullptr;
  }
  std::shared_ptr<commands::otel::otl_check_result_builder_base>
  create_check_result_builder(const std::string&) override {
    return nullptr;
  }
  void force_check(uint64_t, uint64_t) override {}
  certificate_info get_otel_service_certificate_info() override { return {}; }
  void enable_event_handler(bool enable) override {
    enable_calls.push_back(enable);
  }
};
}  // namespace

class event_handlers_external_command_test : public ::testing::Test {
 public:
  void SetUp() override { init_config_state(); }

  void TearDown() override {
    fake_open_telemetry::unload();
    deinit_config_state();
  }
};

/**
 * @brief ENABLE_EVENT_HANDLERS and DISABLE_EVENT_HANDLERS are propagated to
 * the opentelemetry module, so that the agents follow them
 */
TEST_F(event_handlers_external_command_test, propagated_to_otel_module) {
  auto otel = fake_open_telemetry::load();
  pb_config.set_enable_event_handlers(false);

  start_using_event_handlers();
  ASSERT_TRUE(pb_config.enable_event_handlers());
  stop_using_event_handlers();
  ASSERT_FALSE(pb_config.enable_event_handlers());

  std::vector<bool> expected{true, false};
  ASSERT_EQ(otel->enable_calls, expected);
}

/**
 * @brief an external command that doesn't change the state is not propagated
 */
TEST_F(event_handlers_external_command_test, no_change_not_propagated) {
  auto otel = fake_open_telemetry::load();
  pb_config.set_enable_event_handlers(true);

  start_using_event_handlers();
  ASSERT_TRUE(otel->enable_calls.empty());

  pb_config.set_enable_event_handlers(false);
  stop_using_event_handlers();
  ASSERT_TRUE(otel->enable_calls.empty());
}

/**
 * @brief without the opentelemetry module, the external commands still work
 */
TEST_F(event_handlers_external_command_test, without_otel_module) {
  pb_config.set_enable_event_handlers(false);

  start_using_event_handlers();
  ASSERT_TRUE(pb_config.enable_event_handlers());
  stop_using_event_handlers();
  ASSERT_FALSE(pb_config.enable_event_handlers());
}
