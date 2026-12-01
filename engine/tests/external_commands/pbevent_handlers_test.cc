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

#include "../test_engine.hh"
#include "com/centreon/engine/commands/commands.hh"
#include "com/centreon/engine/commands/otel_interface.hh"
#include "com/centreon/engine/configuration/applier/contact.hh"
#include "com/centreon/engine/configuration/applier/host.hh"
#include "com/centreon/engine/configuration/applier/service.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/service.hh"
#include "helper.hh"

using namespace com::centreon;
using namespace com::centreon::engine;

namespace {
/**
 * @brief opentelemetry module stub: enable_event_handler() only records its
 * calls, as when the request is sent to the connected agents
 */
class fake_open_telemetry : public commands::otel::open_telemetry_base {
 public:
  struct enable_call {
    uint64_t host_id;
    uint64_t service_id;
    bool enable;

    bool operator==(const enable_call& right) const {
      return host_id == right.host_id && service_id == right.service_id &&
             enable == right.enable;
    }
  };

  std::vector<enable_call> enable_calls;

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
  void enable_event_handler(uint64_t host_id,
                            uint64_t service_id,
                            bool enable) override {
    enable_calls.push_back({host_id, service_id, enable});
  }
};
}  // namespace

class event_handlers_external_command_test : public TestEngine {
 public:
  void SetUp() override {
    init_config_state();

    configuration::error_cnt err;

    configuration::applier::contact ct_aply;
    configuration::Contact ctct = new_pb_configuration_contact("admin", true);
    ct_aply.add_object(ctct);
    ct_aply.expand_objects(pb_config);
    ct_aply.resolve_object(ctct, err);

    configuration::Host hst =
        new_pb_configuration_host("test_host", "admin", 1);
    configuration::applier::host hst_aply;
    hst_aply.add_object(hst);
    hst_aply.resolve_object(hst, err);

    configuration::Service svc =
        new_pb_configuration_service("test_host", "test_svc", "admin", 2);
    configuration::applier::service svc_aply;
    svc_aply.add_object(svc);
    svc_aply.resolve_object(svc, err);

    service_map const& sm{engine::service::services};
    _svc = sm.begin()->second;
    _hst = engine::host::hosts.begin()->second;
  }

  void TearDown() override {
    _svc.reset();
    _hst.reset();
    fake_open_telemetry::unload();
    deinit_config_state();
  }

 protected:
  std::shared_ptr<engine::service> _svc;
  std::shared_ptr<engine::host> _hst;
};

/**
 * @brief ENABLE_EVENT_HANDLERS and DISABLE_EVENT_HANDLERS are propagated to
 * the opentelemetry module as a global (0, 0) request, so that the agents
 * follow them
 */
TEST_F(event_handlers_external_command_test, propagated_to_otel_module) {
  auto otel = fake_open_telemetry::load();
  pb_config.set_enable_event_handlers(false);

  start_using_event_handlers();
  ASSERT_TRUE(pb_config.enable_event_handlers());
  stop_using_event_handlers();
  ASSERT_FALSE(pb_config.enable_event_handlers());

  std::vector<fake_open_telemetry::enable_call> expected{{0, 0, true},
                                                         {0, 0, false}};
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
 * @brief ENABLE_SVC_EVENT_HANDLER and DISABLE_SVC_EVENT_HANDLER are propagated
 * to the opentelemetry module with the host/service ids of the service, so
 * that the agent enables or disables only this service event handler
 */
TEST_F(event_handlers_external_command_test,
       svc_event_handler_propagated_to_otel_module) {
  auto otel = fake_open_telemetry::load();
  _svc->set_event_handler_enabled(false);

  enable_service_event_handler(_svc.get());
  ASSERT_TRUE(_svc->event_handler_enabled());
  disable_service_event_handler(_svc.get());
  ASSERT_FALSE(_svc->event_handler_enabled());

  std::vector<fake_open_telemetry::enable_call> expected{
      {_svc->host_id(), _svc->service_id(), true},
      {_svc->host_id(), _svc->service_id(), false}};
  ASSERT_EQ(otel->enable_calls, expected);
}

/**
 * @brief a service external command that doesn't change the state is not
 * propagated
 */
TEST_F(event_handlers_external_command_test,
       svc_event_handler_no_change_not_propagated) {
  auto otel = fake_open_telemetry::load();
  _svc->set_event_handler_enabled(false);

  enable_service_event_handler(_svc.get());
  ASSERT_EQ(otel->enable_calls.size(), 1U);

  // already enabled: no new call
  enable_service_event_handler(_svc.get());
  disable_service_event_handler(_svc.get());
  disable_service_event_handler(_svc.get());
  ASSERT_EQ(otel->enable_calls.size(), 2U);
  ASSERT_EQ(otel->enable_calls.back().enable, false);
}

/**
 * @brief ENABLE_HOST_EVENT_HANDLER and DISABLE_HOST_EVENT_HANDLER are
 * propagated to the opentelemetry module with the host id and a service id of
 * 0, the id of the host check on the agent
 */
TEST_F(event_handlers_external_command_test,
       host_event_handler_propagated_to_otel_module) {
  auto otel = fake_open_telemetry::load();
  _hst->set_event_handler_enabled(false);

  enable_host_event_handler(_hst.get());
  ASSERT_TRUE(_hst->event_handler_enabled());
  disable_host_event_handler(_hst.get());
  ASSERT_FALSE(_hst->event_handler_enabled());

  std::vector<fake_open_telemetry::enable_call> expected{
      {_hst->host_id(), 0, true}, {_hst->host_id(), 0, false}};
  ASSERT_EQ(otel->enable_calls, expected);
}

/**
 * @brief a host external command that doesn't change the state is not
 * propagated
 */
TEST_F(event_handlers_external_command_test,
       host_event_handler_no_change_not_propagated) {
  auto otel = fake_open_telemetry::load();
  _hst->set_event_handler_enabled(false);

  enable_host_event_handler(_hst.get());
  ASSERT_EQ(otel->enable_calls.size(), 1U);

  // already enabled: no new call
  enable_host_event_handler(_hst.get());
  disable_host_event_handler(_hst.get());
  disable_host_event_handler(_hst.get());
  ASSERT_EQ(otel->enable_calls.size(), 2U);
  ASSERT_EQ(otel->enable_calls.back().enable, false);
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

  enable_service_event_handler(_svc.get());
  ASSERT_TRUE(_svc->event_handler_enabled());
  disable_service_event_handler(_svc.get());
  ASSERT_FALSE(_svc->event_handler_enabled());

  enable_host_event_handler(_hst.get());
  ASSERT_TRUE(_hst->event_handler_enabled());
  disable_host_event_handler(_hst.get());
  ASSERT_FALSE(_hst->event_handler_enabled());
}
