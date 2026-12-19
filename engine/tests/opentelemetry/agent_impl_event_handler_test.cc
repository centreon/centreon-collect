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

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include "com/centreon/engine/contact.hh"
#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/service.hh"

#include "com/centreon/engine/command_manager.hh"
#include "com/centreon/engine/configuration/applier/connector.hh"
#include "com/centreon/engine/configuration/applier/contact.hh"
#include "com/centreon/engine/configuration/applier/host.hh"
#include "com/centreon/engine/configuration/applier/service.hh"

#include "centreon_agent/agent.grpc.pb.h"
#include "com/centreon/engine/modules/opentelemetry/centreon_agent/agent_impl.hh"
#include "com/centreon/engine/modules/opentelemetry/otl_server.hh"

#include "../test_engine.hh"
#include "helper.hh"

using namespace com::centreon::engine;
using namespace com::centreon::engine::modules::opentelemetry;
using centreon_agent::agent_impl_base;
namespace agent = com::centreon::agent;

extern std::unique_ptr<com::centreon::common::crypto::aes256>
    credentials_decrypt;

namespace {

constexpr std::string_view listen_address = "127.0.0.1:4627";

constexpr std::string_view token =
    "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9."
    "eyJpc3MiOiJjZW50cmVvbjY2MjQxIiwiaWF0IjoxNzQ0MDk3MDgxLCJleHAiOjkyMjMzNzIwMz"
    "V9.QkrT77i211-CvXoXqaBxRMzxajzA3-DK-DGVrbvJWA8";

/**
 * @brief agent side of the stream, synchronous: it sends AgentInfo and reads
 * the messages of Engine one by one. The deadline ends a test that waits for a
 * message that never comes.
 */
class fake_agent {
  std::unique_ptr<agent::AgentService::Stub> _stub;
  grpc::ClientContext _context;
  std::unique_ptr<
      grpc::ClientReaderWriter<agent::MessageFromAgent, agent::MessageToAgent>>
      _stream;

 public:
  fake_agent() {
    _stub = agent::AgentService::NewStub(grpc::CreateChannel(
        std::string(listen_address), grpc::InsecureChannelCredentials()));
    _context.AddMetadata("authorization", fmt::format("Bearer {}", token));
    _context.set_deadline(std::chrono::system_clock::now() +
                          std::chrono::seconds(30));
    _stream = _stub->Export(&_context);
    agent::MessageFromAgent init;
    init.mutable_init()->set_host("test_host");
    _stream->Write(init);
  }

  ~fake_agent() {
    _stream->WritesDone();
    _context.TryCancel();
    _stream->Finish();
  }

  agent::MessageToAgent read() {
    agent::MessageToAgent ret;
    EXPECT_TRUE(_stream->Read(&ret));
    return ret;
  }
};

const agent::Service* find_service(const agent::AgentConfiguration& conf,
                                   uint64_t host_id,
                                   uint64_t service_id) {
  for (const agent::Service& serv : conf.services()) {
    if (serv.host_id() == host_id && serv.service_id() == service_id) {
      return &serv;
    }
  }
  return nullptr;
}

}  // namespace

/**
 * @brief Engine with one host (id 1) and two services (ids 1 and 2) checked
 * by the agent. Engine work runs in the command_manager, on one thread, as in
 * the main loop of Engine.
 */
class agent_impl_event_handler_test : public TestEngine {
 protected:
  std::shared_ptr<asio::io_context> _io_context;
  asio::executor_work_guard<asio::io_context::executor_type> _worker;
  std::thread _io_ctx_thread;
  centreon_agent::agent_stat::pointer _stats;
  centreon_agent::agent_config::pointer _agent_conf;
  std::shared_ptr<otl_server> _server;

  std::atomic_bool _stop_engine_loop{false};
  std::thread _engine_loop;

 public:
  agent_impl_event_handler_test()
      : _io_context(std::make_shared<asio::io_context>()),
        _worker{asio::make_work_guard(*_io_context)},
        _io_ctx_thread([this] { _io_context->run(); }),
        _stats(std::make_shared<centreon_agent::agent_stat>(_io_context)),
        _agent_conf(std::make_shared<centreon_agent::agent_config>(1, 10, 5)) {}

  ~agent_impl_event_handler_test() {
    _io_context->stop();
    _io_ctx_thread.join();
  }

  void SetUp() override {
    com::centreon::engine::timeperiods.clear();
    contact::contacts.clear();
    host::hosts.clear();
    host::hosts_by_id.clear();
    service::services.clear();
    service::services_by_id.clear();

    init_config_state();
    agent_impl_base::reset_event_handler();
    pb_config.set_enable_event_handlers(true);
    ::credentials_decrypt.reset();

    configuration::applier::connector conn_aply;
    configuration::Connector cnn;
    configuration::connector_helper cnn_hlp(&cnn);
    cnn.set_connector_name("agent");
    cnn.set_connector_line(
        "opentelemetry "
        "--processor=nagios_telegraf --extractor=attributes "
        "--host_path=resource_metrics.scope_metrics.data.data_points."
        "attributes.host "
        "--service_path=resource_metrics.scope_metrics.data.data_points."
        "attributes.service");
    conn_aply.add_object(cnn);

    configuration::error_cnt err;
    configuration::applier::contact ct_aply;
    configuration::Contact ctct{new_pb_configuration_contact("admin", true)};
    ct_aply.add_object(ctct);
    ct_aply.expand_objects(pb_config);
    ct_aply.resolve_object(ctct, err);

    configuration::Host hst =
        new_pb_configuration_host("test_host", "admin", 1, "agent", 1);
    configuration::applier::host hst_aply;
    hst_aply.add_object(hst);

    configuration::applier::service svc_aply;
    configuration::Service svc = new_pb_configuration_service(
        "test_host", "test_svc", "admin", 1, "agent", 2);
    svc.set_event_handler_enabled(true);
    svc_aply.add_object(svc);

    configuration::Service svc2 = new_pb_configuration_service(
        "test_host", "test_svc_2", "admin", 2, "agent", 3);
    svc2.set_event_handler_enabled(false);
    svc_aply.add_object(svc2);

    hst_aply.resolve_object(hst, err);
    svc_aply.resolve_object(svc, err);
    svc_aply.resolve_object(svc2, err);

    _server = otl_server::load(
        _io_context,
        std::make_shared<grpc_config>(
            std::string(listen_address), false,
            std::make_shared<const absl::flat_hash_set<std::string>>(
                absl::flat_hash_set<std::string>{std::string(token)})),
        _agent_conf, [](const metric_request_ptr&) {}, spdlog::default_logger(),
        _stats);

    _engine_loop = std::thread([this] {
      while (!_stop_engine_loop) {
        command_manager::instance().execute();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    });
  }

  void TearDown() override {
    _stop_engine_loop = true;
    _engine_loop.join();
    _server->shutdown(std::chrono::seconds(15));
    _server.reset();
    agent_impl_base::reset_event_handler();
    deinit_config_state();
  }

  /**
   * @brief run a job in the Engine loop and wait for its end
   */
  template <typename job_type>
  void run_in_engine(job_type&& job) {
    std::packaged_task<int()> task([job = std::forward<job_type>(job)]() {
      job();
      return 0;
    });
    std::future<int> done = task.get_future();
    command_manager::instance().enqueue(std::move(task));
    ASSERT_EQ(done.wait_for(std::chrono::seconds(10)),
              std::future_status::ready);
  }

  /**
   * @brief recompute the configuration of every agent, then send a ForceCheck
   * of service 1. The command_manager queue keeps this order, so the next
   * message read by the agent is a configuration only if Engine found one to
   * send.
   */
  void recompute_config_then_force_check() {
    run_in_engine([this] {
      agent_impl_base::all_agent_calc_and_send_config_if_needed(_agent_conf);
    });
    run_in_engine([] { agent_impl_base::force_check(1, 1); });
  }
};

/**
 * @brief the configuration sent to the agent carries the global switch and the
 * switch of each service
 */
TEST_F(agent_impl_event_handler_test, config_carries_event_handler_state) {
  fake_agent agt;
  agent::MessageToAgent conf = agt.read();
  ASSERT_TRUE(conf.has_config());
  ASSERT_TRUE(conf.config().event_handler_enabled());

  const agent::Service* serv1 = find_service(conf.config(), 1, 1);
  const agent::Service* serv2 = find_service(conf.config(), 1, 2);
  ASSERT_NE(serv1, nullptr);
  ASSERT_NE(serv2, nullptr);
  ASSERT_TRUE(serv1->event_handler_enabled());
  ASSERT_FALSE(serv2->event_handler_enabled());
}

/**
 * @brief the configuration follows enable_event_handlers of Engine
 */
TEST_F(agent_impl_event_handler_test, config_follows_engine_global_switch) {
  pb_config.set_enable_event_handlers(false);
  fake_agent agt;
  agent::MessageToAgent conf = agt.read();
  ASSERT_TRUE(conf.has_config());
  ASSERT_FALSE(conf.config().event_handler_enabled());
}

/**
 * @brief DISABLE_EVENT_HANDLERS sends an EnableEventHandler message, and the
 * next configuration computation sends nothing as the agent already has this
 * state
 */
TEST_F(agent_impl_event_handler_test, global_switch_sent_once) {
  fake_agent agt;
  ASSERT_TRUE(agt.read().has_config());

  run_in_engine([] { agent_impl_base::enable_event_handler(0, 0, false); });
  agent::MessageToAgent mess = agt.read();
  ASSERT_TRUE(mess.has_enable_event_handler());
  ASSERT_EQ(mess.enable_event_handler().host_id(), 0U);
  ASSERT_EQ(mess.enable_event_handler().service_id(), 0U);
  ASSERT_FALSE(mess.enable_event_handler().enable());

  recompute_config_then_force_check();
  ASSERT_TRUE(agt.read().has_force_check());
}

/**
 * @brief ENABLE_SVC_EVENT_HANDLER sends an EnableEventHandler message for the
 * service, and the next configuration computation sends nothing as the agent
 * already has this state
 */
TEST_F(agent_impl_event_handler_test, service_switch_sent_once) {
  fake_agent agt;
  ASSERT_TRUE(agt.read().has_config());

  run_in_engine([] { agent_impl_base::enable_event_handler(1, 2, true); });
  agent::MessageToAgent mess = agt.read();
  ASSERT_TRUE(mess.has_enable_event_handler());
  ASSERT_EQ(mess.enable_event_handler().host_id(), 1U);
  ASSERT_EQ(mess.enable_event_handler().service_id(), 2U);
  ASSERT_TRUE(mess.enable_event_handler().enable());

  recompute_config_then_force_check();
  ASSERT_TRUE(agt.read().has_force_check());
}

/**
 * @brief a service that no agent checks gives no message
 */
TEST_F(agent_impl_event_handler_test, unknown_service_switch_not_sent) {
  fake_agent agt;
  ASSERT_TRUE(agt.read().has_config());

  run_in_engine([] { agent_impl_base::enable_event_handler(1, 3, true); });
  run_in_engine([] { agent_impl_base::force_check(1, 1); });
  ASSERT_TRUE(agt.read().has_force_check());
}

/**
 * @brief the switches set by external commands override the Engine
 * configuration in the configuration sent to an agent that connects later
 */
TEST_F(agent_impl_event_handler_test, switches_applied_to_new_agent) {
  run_in_engine([] {
    agent_impl_base::enable_event_handler(0, 0, false);
    agent_impl_base::enable_event_handler(1, 1, false);
    agent_impl_base::enable_event_handler(1, 2, true);
  });

  fake_agent agt;
  agent::MessageToAgent conf = agt.read();
  ASSERT_TRUE(conf.has_config());
  ASSERT_FALSE(conf.config().event_handler_enabled());

  const agent::Service* serv1 = find_service(conf.config(), 1, 1);
  const agent::Service* serv2 = find_service(conf.config(), 1, 2);
  ASSERT_NE(serv1, nullptr);
  ASSERT_NE(serv2, nullptr);
  ASSERT_FALSE(serv1->event_handler_enabled());
  ASSERT_TRUE(serv2->event_handler_enabled());
}

/**
 * @brief a reload (reset_event_handler) drops the switches set by external
 * commands: the configuration sent next follows the Engine configuration again
 */
TEST_F(agent_impl_event_handler_test, switches_dropped_on_reload) {
  run_in_engine([] {
    agent_impl_base::enable_event_handler(0, 0, false);
    agent_impl_base::enable_event_handler(1, 1, false);
    agent_impl_base::enable_event_handler(1, 2, true);
    agent_impl_base::reset_event_handler();
  });

  fake_agent agt;
  agent::MessageToAgent conf = agt.read();
  ASSERT_TRUE(conf.has_config());
  ASSERT_TRUE(conf.config().event_handler_enabled());

  const agent::Service* serv1 = find_service(conf.config(), 1, 1);
  const agent::Service* serv2 = find_service(conf.config(), 1, 2);
  ASSERT_NE(serv1, nullptr);
  ASSERT_NE(serv2, nullptr);
  ASSERT_TRUE(serv1->event_handler_enabled());
  ASSERT_FALSE(serv2->event_handler_enabled());
}

/**
 * @brief with credentials encryption, the event handler command lines are sent
 * encrypted like the check command line; without it, they are sent as is
 */
TEST_F(agent_impl_event_handler_test, event_handlers_encrypted) {
  ::credentials_decrypt =
      std::make_unique<com::centreon::common::crypto::aes256>(
          "SGVsbG8gd29ybGQsIGRvZywgY2F0LCBwdXBwaWVzLgo=", "U2FsdA==");
  struct cred_eraser {
    ~cred_eraser() { ::credentials_decrypt.reset(); }
  } eraser;

  auto decrypted = [](const std::string& field) {
    EXPECT_EQ(field.compare(0, 9, "encrypt::"), 0) << field;
    return ::credentials_decrypt->decrypt(std::string_view(field).substr(9));
  };

  agent::AgentConfiguration encrypted;
  ASSERT_TRUE(centreon_agent::detail::add_command_to_agent_conf(
      "cmd", "/usr/bin/check secret", "test_svc", 1, 1, 1, 1, 3, "", "",
      "/usr/bin/global_handler secret", "/usr/bin/handler secret", true,
      &encrypted, spdlog::default_logger(), "peer", true));
  ASSERT_EQ(encrypted.services_size(), 1);
  const agent::Service& serv = encrypted.services(0);
  EXPECT_EQ(decrypted(serv.command_line()), "/usr/bin/check secret");
  EXPECT_EQ(decrypted(serv.global_event_handler()),
            "/usr/bin/global_handler secret");
  EXPECT_EQ(decrypted(serv.event_handler()), "/usr/bin/handler secret");

  agent::AgentConfiguration plain;
  ASSERT_TRUE(centreon_agent::detail::add_command_to_agent_conf(
      "cmd", "/usr/bin/check secret", "test_svc", 1, 1, 1, 1, 3, "", "",
      "/usr/bin/global_handler secret", "/usr/bin/handler secret", true, &plain,
      spdlog::default_logger(), "peer", false));
  ASSERT_EQ(plain.services_size(), 1);
  EXPECT_EQ(plain.services(0).global_event_handler(),
            "/usr/bin/global_handler secret");
  EXPECT_EQ(plain.services(0).event_handler(), "/usr/bin/handler secret");
}
