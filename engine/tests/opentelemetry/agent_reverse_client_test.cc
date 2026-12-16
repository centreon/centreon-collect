/**
 * Copyright 2024 Centreon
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

#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/service.hh"

#include "com/centreon/engine/command_manager.hh"

#include "opentelemetry/proto/collector/metrics/v1/metrics_service.pb.h"
#include "opentelemetry/proto/common/v1/common.pb.h"
#include "opentelemetry/proto/metrics/v1/metrics.pb.h"

#include "com/centreon/engine/modules/opentelemetry/centreon_agent/agent_reverse_client.hh"
#include "com/centreon/engine/modules/opentelemetry/centreon_agent/to_agent_connector.hh"
#include "com/centreon/engine/modules/opentelemetry/centreon_agent/agent_impl.hh"
#include "com/centreon/engine/modules/opentelemetry/centreon_agent/agent_service.hh"
#include "centreon_agent/agent.grpc.pb.h"

using namespace com::centreon::engine::modules::opentelemetry;
using namespace com::centreon::engine::modules::opentelemetry::centreon_agent;

extern std::shared_ptr<asio::io_context> g_io_context;

struct fake_connector : public to_agent_connector {
  using config_to_fake = absl::btree_map<grpc_config::pointer,
                                         std::shared_ptr<to_agent_connector>,
                                         grpc_config_compare>;

  fake_connector(const grpc_config::pointer& conf,
                 const std::shared_ptr<boost::asio::io_context>& io_context,
                 const centreon_agent::agent_config::pointer& agent_conf,
                 const metric_handler& handler,
                 const std::shared_ptr<spdlog::logger>& logger,
                 const agent_stat::pointer& stats)
      : to_agent_connector(conf,
                           io_context,
                           agent_conf,
                           handler,
                           logger,
                           stats) {}

  void start() override {
    all_fake.emplace(std::static_pointer_cast<grpc_config>(get_conf()),
                     shared_from_this());
  }

  static std::shared_ptr<to_agent_connector> load(
      const grpc_config::pointer& conf,
      const std::shared_ptr<boost::asio::io_context>& io_context,
      const centreon_agent::agent_config::pointer& agent_conf,
      const metric_handler& handler,
      const std::shared_ptr<spdlog::logger>& logger,
      const agent_stat::pointer& stats) {
    std::shared_ptr<to_agent_connector> ret = std::make_shared<fake_connector>(
        conf, io_context, agent_conf, handler, logger, stats);
    ret->start();
    return ret;
  }

  static config_to_fake all_fake;

  void shutdown() override {
    all_fake.erase(std::static_pointer_cast<grpc_config>(get_conf()));
  }
};

fake_connector::config_to_fake fake_connector::all_fake;

class my_agent_reverse_client : public agent_reverse_client {
  agent_stat::pointer _stats = std::make_shared<agent_stat>(g_io_context);

 public:
  my_agent_reverse_client(
      const std::shared_ptr<boost::asio::io_context>& io_context,
      const metric_handler& handler,
      const std::shared_ptr<spdlog::logger>& logger,
      const agent_stat::pointer& stats)
      : agent_reverse_client(io_context, handler, logger, stats) {}

  agent_reverse_client::config_to_client::iterator
  _create_new_client_connection(
      const grpc_config::pointer& agent_endpoint,
      const agent_config::pointer& agent_conf) override {
    return _agents
        .try_emplace(
            agent_endpoint,
            fake_connector::load(agent_endpoint, _io_context, agent_conf,
                                 _metric_handler, _logger, _stats))
        .first;
  }

  void _shutdown_connection(config_to_client::const_iterator to_delete) {
    to_delete->second->shutdown();
  }
};

TEST(agent_reverse_client, update_config) {
  agent_stat::pointer stats = std::make_shared<agent_stat>(g_io_context);
  my_agent_reverse_client to_test(
      g_io_context, [](const metric_request_ptr&) {}, spdlog::default_logger(),
      stats);

  ASSERT_TRUE(fake_connector::all_fake.empty());

  auto agent_conf = std::shared_ptr<centreon_agent::agent_config>(
      new centreon_agent::agent_config(
          60, 100, 10, {std::make_shared<grpc_config>("host1:port1", false)}));
  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 1);
  ASSERT_EQ(fake_connector::all_fake.begin()->first,
            *agent_conf->get_agent_grpc_reverse_conf().begin());
  agent_conf = std::make_shared<centreon_agent::agent_config>(1, 100, 10);
  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 0);

  agent_conf = std::shared_ptr<centreon_agent::agent_config>(
      new centreon_agent::agent_config(
          60, 100, 10,
          {std::make_shared<grpc_config>("host1:port1", false),
           std::make_shared<grpc_config>("host1:port3", false)}));
  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 2);
  auto first_conn = fake_connector::all_fake.begin()->second;
  auto second_conn = (++fake_connector::all_fake.begin())->second;
  agent_conf = std::shared_ptr<centreon_agent::agent_config>(
      new centreon_agent::agent_config(
          60, 100, 10,
          {std::make_shared<grpc_config>("host1:port1", false),
           std::make_shared<grpc_config>("host1:port2", false),
           std::make_shared<grpc_config>("host1:port3", false)}));

  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 3);
  ASSERT_EQ(fake_connector::all_fake.begin()->second, first_conn);
  ASSERT_EQ((++(++fake_connector::all_fake.begin()))->second, second_conn);
  second_conn = (++fake_connector::all_fake.begin())->second;
  auto third_conn = (++(++fake_connector::all_fake.begin()))->second;

  agent_conf = std::shared_ptr<centreon_agent::agent_config>(
      new centreon_agent::agent_config(
          60, 100, 10,
          {std::make_shared<grpc_config>("host1:port1", false),
           std::make_shared<grpc_config>("host1:port3", false)}));
  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 2);
  ASSERT_EQ(fake_connector::all_fake.begin()->second, first_conn);
  ASSERT_EQ((++fake_connector::all_fake.begin())->second, third_conn);

  agent_conf = std::shared_ptr<centreon_agent::agent_config>(
      new centreon_agent::agent_config(
          60, 100, 10, {std::make_shared<grpc_config>("host1:port3", false)}));
  to_test.update(agent_conf);
  ASSERT_EQ(fake_connector::all_fake.size(), 1);
  ASSERT_EQ(fake_connector::all_fake.begin()->second, third_conn);
}

/**
 * @brief to_agent_connector that records the time of each connection attempt
 * Like Engine at module load, a configuration is pushed right after the first
 * attempt: both its read and its write fail.
 */
class counting_connector : public to_agent_connector {
  agent_config::pointer _agent_conf;
  absl::Mutex _m;
  std::vector<std::chrono::steady_clock::time_point> _starts
      ABSL_GUARDED_BY(_m);

 public:
  counting_connector(const grpc_config::pointer& conf,
                     const agent_config::pointer& agent_conf,
                     const agent_stat::pointer& stats,
                     std::chrono::milliseconds reconnect_delay)
      : to_agent_connector(conf,
                           g_io_context,
                           agent_conf,
                           [](const metric_request_ptr&) {},
                           spdlog::default_logger(),
                           stats),
        _agent_conf(agent_conf) {
    _reconnect_delay = reconnect_delay;
  }

  void start() override {
    bool first;
    {
      absl::MutexLock l(_m);
      first = _starts.empty();
      _starts.push_back(std::chrono::steady_clock::now());
    }
    to_agent_connector::start();
    if (first) {
      agent_impl_base::all_agent_calc_and_send_config_if_needed(_agent_conf);
      // run the queued configuration computation, as the engine loop does
      com::centreon::engine::command_manager::instance().execute();
    }
  }

  bool wait_for_starts(size_t nb, std::chrono::seconds timeout) {
    absl::MutexLock l(_m);
    auto enough = [this, nb]() ABSL_SHARED_LOCKS_REQUIRED(_m) {
      return _starts.size() >= nb;
    };
    return _m.AwaitWithTimeout(absl::Condition(&enough),
                               absl::FromChrono(timeout));
  }

  std::chrono::steady_clock::time_point start_time(size_t index) {
    absl::MutexLock l(_m);
    return _starts[index];
  }
};

/**
 * @brief with no agent listening, each failed connection must ask for exactly
 * one reconnection: neither its read and write failures nor the cancellation
 * of a replaced connection may schedule more, otherwise attempts multiply and
 * kill the established connections
 */
TEST(agent_reverse_client, one_reconnection_per_failure) {
  // a port with no listener: connections are refused
  unsigned short port;
  {
    asio::ip::tcp::acceptor acceptor(
        *g_io_context,
        asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
    port = acceptor.local_endpoint().port();
  }

  constexpr std::chrono::milliseconds reconnect_delay(500);
  agent_stat::pointer stats = std::make_shared<agent_stat>(g_io_context);
  auto agent_conf = std::make_shared<agent_config>(60, 100, 10);
  auto to_test = std::make_shared<counting_connector>(
      std::make_shared<grpc_config>(fmt::format("127.0.0.1:{}", port), false),
      agent_conf, stats, reconnect_delay);
  to_test->start();

  bool four_attempts = to_test->wait_for_starts(4, std::chrono::seconds(20));
  to_test->shutdown();
  ASSERT_TRUE(four_attempts) << "reconnections expected after failures";

  // one reconnection per failure: the 4th attempt comes 3 delays after the
  // first one. Duplicated reconnections bring it after 1 or 2 delays.
  ASSERT_GE(to_test->start_time(3) - to_test->start_time(0),
            reconnect_delay * 5 / 2);
}

/**
 * @brief agent side of a reversed connection: it accepts the stream of Engine,
 * identifies itself and reads until Engine cuts the stream
 */
class fake_reverse_agent final
    : public com::centreon::agent::ReversedAgentService::Service {
  absl::Mutex _m;
  bool _connected ABSL_GUARDED_BY(_m) = false;
  bool _ended ABSL_GUARDED_BY(_m) = false;

 public:
  ::grpc::Status Import(
      ::grpc::ServerContext*,
      ::grpc::ServerReaderWriter<com::centreon::agent::MessageFromAgent,
                                 com::centreon::agent::MessageToAgent>* stream)
      override {
    com::centreon::agent::MessageFromAgent init;
    init.mutable_init()->set_host("test_host");
    stream->Write(init);
    {
      absl::MutexLock l(&_m);
      _connected = true;
    }
    com::centreon::agent::MessageToAgent msg;
    while (stream->Read(&msg)) {
    }
    absl::MutexLock l(&_m);
    _ended = true;
    return ::grpc::Status::OK;
  }

  bool wait_connected(std::chrono::milliseconds timeout) {
    absl::MutexLock l(&_m);
    return _m.AwaitWithTimeout(absl::Condition(&_connected),
                               absl::FromChrono(timeout));
  }

  bool wait_ended(std::chrono::milliseconds timeout) {
    absl::MutexLock l(&_m);
    return _m.AwaitWithTimeout(absl::Condition(&_ended),
                               absl::FromChrono(timeout));
  }
};

/**
 * @brief the otl server shuts down the connections it has accepted, on reload
 * and unload. Accepted and reverse connections share the same instance
 * containers: the reverse ones must stay connected.
 */
TEST(agent_reverse_client, shutdown_all_accepted_keeps_reverse_connections) {
  fake_reverse_agent agent;
  int port = 0;
  ::grpc::ServerBuilder builder;
  builder.AddListeningPort("127.0.0.1:0", ::grpc::InsecureServerCredentials(),
                           &port);
  builder.RegisterService(&agent);
  std::unique_ptr<::grpc::Server> server = builder.BuildAndStart();
  ASSERT_TRUE(server);

  agent_stat::pointer stats = std::make_shared<agent_stat>(g_io_context);
  std::shared_ptr<to_agent_connector> connector = to_agent_connector::load(
      std::make_shared<grpc_config>(fmt::format("127.0.0.1:{}", port), false),
      g_io_context, std::make_shared<agent_config>(60, 100, 10),
      [](const metric_request_ptr&) {}, spdlog::default_logger(), stats);

  ASSERT_TRUE(agent.wait_connected(std::chrono::seconds(10)));

  agent_service::shutdown_all_accepted();
  // a shutdown cancels the stream at once: one second is enough to see it
  bool cut_by_accepted_shutdown = agent.wait_ended(std::chrono::seconds(1));

  // control: shutting down the connector itself does end the stream
  connector->shutdown();
  bool cut_by_connector_shutdown = agent.wait_ended(std::chrono::seconds(10));

  // the init received by Engine queued a configuration computation
  com::centreon::engine::command_manager::instance().execute();
  server->Shutdown(std::chrono::system_clock::now() + std::chrono::seconds(5));

  ASSERT_FALSE(cut_by_accepted_shutdown)
      << "shutdown of accepted connections cut a reverse connection";
  ASSERT_TRUE(cut_by_connector_shutdown);
}
