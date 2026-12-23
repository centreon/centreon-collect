/**
 * Copyright 2025 Centreon
 * Licensed under the Apache License, Version 2.0(the "License");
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

#include <grpcpp/support/server_callback.h>
#include <grpcpp/support/status.h>
#include <gtest/gtest.h>

#include "common/crypto/cert_tree.hh"
#include "grpc/grpc_test.grpc.pb.h"

#include "com/centreon/common/grpc/grpc_client.hh"
#include "com/centreon/common/grpc/grpc_server.hh"
#include "grpc/grpc_test.pb.h"

extern std::shared_ptr<asio::io_context> g_io_context;
extern std::shared_ptr<spdlog::logger> glogger;

namespace crypto = com::centreon::common::crypto;

class grpc_test : public ::testing::Test {
 protected:
  static std::unique_ptr<crypto::cert_tree> _cert_generator;
  static std::string _key;
  static std::string _crt;

 public:
  static void SetUpTestSuite() {
    EVP_PKEY* key;
    X509* crt;

    std::tie(crt, key) = crypto::cert_tree::generate_self_signed_ca_key_pair(
        crypto::cn_to_name_entries("root ca"), 60);
    _cert_generator = std::make_unique<crypto::cert_tree>(crt, key);
    _key = crypto::cert_tree::key_to_string(key);
    _crt = crypto::cert_tree::cert_to_string(crt);

    // crypto::cert_tree::cert_to_file(crt, "/tmp/grpc_ca.crt");
  }
};

std::string grpc_test::_key;
std::string grpc_test::_crt;
std::unique_ptr<crypto::cert_tree> grpc_test::_cert_generator;

namespace com::centreon::common::grpc::test {
class server_reactor
    : public ::grpc::ServerBidiReactor<MessageToServer, MessageToClient> {
  MessageToServer _request;
  MessageToClient _response;

 public:
  server_reactor() { StartRead(&_request); }

  void OnReadDone(bool ok) override {
    if (ok) {
      _response.set_int_value(_request.int_value());
      StartWrite(&_response);
    } else {
      Finish(::grpc::Status::OK);
    }
  }

  void OnWriteDone(bool ok) override {
    if (ok) {
      StartRead(&_request);
    }
  }

  // server version
  void OnDone() override { delete this; }
};

class grpc_server : public common::grpc::grpc_server_base,
                    public std::enable_shared_from_this<grpc_server>,
                    public TestService::Service {
 public:
  grpc_server(const std::shared_ptr<common::grpc::grpc_config>& conf)
      : common::grpc::grpc_server_base(conf, glogger) {}

  void start() {
    ::grpc::Service::MarkMethodCallback(
        0,
        new ::grpc::internal::CallbackBidiHandler<MessageToServer,
                                                  MessageToClient>(
            [me = shared_from_this()](::grpc::CallbackServerContext* context) {
              return me->Export(context);
            }));

    _init([this](::grpc::ServerBuilder& builder) {
      builder.RegisterService(this);
    });
  }

  ::grpc::Status Export(
      ::grpc::ServerContext*,
      ::grpc::ServerReaderWriter<::com::centreon::common::MessageToClient,
                                 ::com::centreon::common::MessageToServer>*)
      override {
    abort();
    return ::grpc::Status(::grpc::StatusCode::UNIMPLEMENTED, "");
  }

  ::grpc::ServerBidiReactor<MessageToServer, MessageToClient>* Export(
      ::grpc::CallbackServerContext* context) {
    auto authctx = context->auth_context();

    return new server_reactor();
  }
};

class client_reactor
    : public ::grpc::ClientBidiReactor<MessageToServer, MessageToClient>,
      public std::enable_shared_from_this<client_reactor> {
  MessageToServer _request;
  MessageToClient _response;
  uint32_t _received_value ABSL_LOCKS_EXCLUDED(_received_value_m);
  mutable absl::Mutex _received_value_m;
  ::grpc::ClientContext _context;

 public:
  ::grpc::ClientContext& get_context() { return _context; }

  static std::set<std::shared_ptr<client_reactor>> instances;

  void send_to_server(uint32_t value) {
    _request.set_int_value(value);
    StartWrite(&_request);
  }

  bool wait(uint32_t expected_received_value) {
    absl::MutexLock l(_received_value_m);

    struct waiter {
      uint32_t expected;
      uint32_t* received;

      bool operator()() const { return expected == *received; }
    };

    waiter wait = {expected_received_value, &_received_value};
    return _received_value_m.AwaitWithTimeout(absl::Condition(&wait),
                                              absl::Seconds(5));
  }

  void OnWriteDone(bool ok) override {
    if (ok) {
      StartRead(&_response);
    }
  }

  void OnReadDone(bool ok) override {
    if (ok) {
      absl::MutexLock l(_received_value_m);
      SPDLOG_LOGGER_INFO(glogger, "receive {}", _response.int_value());
      _received_value = _response.int_value();
    }
  }

  void OnDone(const ::grpc::Status&) override {
    instances.erase(shared_from_this());
  }

  void shutdown() { _context.TryCancel(); }
};

std::set<std::shared_ptr<client_reactor>> client_reactor::instances;

class grpc_client : public common::grpc::grpc_client_base {
  std::unique_ptr<TestService::Stub> _stub;

  std::shared_ptr<client_reactor> _reactor;

 public:
  grpc_client(const std::shared_ptr<common::grpc::grpc_config>& conf)
      : common::grpc::grpc_client_base(conf, glogger) {
    _stub = std::move(TestService::NewStub(_channel));
  }

  void start(uint32_t value_to_send) {
    _reactor = std::make_shared<client_reactor>();
    client_reactor::instances.insert(_reactor);
    auto& context = _reactor->get_context();
    auto auth = context.auth_context();
    _stub->async()->Export(&context, _reactor.get());
    _reactor->send_to_server(value_to_send);
    _reactor->StartCall();
  }

  bool wait(uint32_t expected_received_value) {
    return _reactor->wait(expected_received_value);
  }

  void shutdown() {
    if (_reactor) {
      _reactor->shutdown();
    }
  }
};

}  // namespace com::centreon::common::grpc::test

using namespace com::centreon::common::grpc;

/**
 * @brief we create a server with a key cert pair and we use cert as ca for
 * client
 * connection must succeed
 *
 */
TEST_F(grpc_test, with_cert_verify) {
  auto key_cert = _cert_generator->generate_cert_key_pair(
      crypto::cn_to_name_entries("localhost"), 60);
  std::string key = crypto::cert_tree::key_to_string(key_cert.second);
  std::string crt = crypto::cert_tree::cert_to_string(key_cert.first);
  std::shared_ptr<grpc_config> server_conf = std::make_shared<grpc_config>(
      "localhost:7894", true, crt, key, "", "", false, 60);

  std::shared_ptr<test::grpc_server> server =
      std::make_shared<test::grpc_server>(server_conf);
  server->start();

  std::shared_ptr<grpc_config> client_conf = std::make_shared<grpc_config>(
      "localhost:7894", true, "", "", crt, "", false, 60);
  std::shared_ptr<test::grpc_client> client =
      std::make_shared<test::grpc_client>(client_conf);

  uint32_t value = rand();
  SPDLOG_LOGGER_INFO(glogger, "start test with value {}", value);
  client->start(value);
  ASSERT_TRUE(client->wait(value));

  client->shutdown();
  server->shutdown(std::chrono::seconds(2));
}

/**
 * @brief we create a server with a key cert pair and we use cert's ca as ca for
 * client
 * connection must succeed
 *
 */
TEST_F(grpc_test, with_root_cert_verify) {
  auto key_cert = _cert_generator->generate_cert_key_pair(
      crypto::cn_to_name_entries("localhost"), 60);
  std::string key = crypto::cert_tree::key_to_string(key_cert.second);
  std::string crt = crypto::cert_tree::cert_to_string(key_cert.first);

  std::shared_ptr<grpc_config> server_conf = std::make_shared<grpc_config>(
      "localhost:7894", true, crt, key, _crt, "", false, 60);

  std::shared_ptr<test::grpc_server> server =
      std::make_shared<test::grpc_server>(server_conf);
  server->start();

  std::shared_ptr<grpc_config> client_conf = std::make_shared<grpc_config>(
      "localhost:7894", true, "", "", _crt, "", false, 60);
  std::shared_ptr<test::grpc_client> client =
      std::make_shared<test::grpc_client>(client_conf);

  uint32_t value = rand();
  SPDLOG_LOGGER_INFO(glogger, "start test with value {}", value);
  client->start(value);
  ASSERT_TRUE(client->wait(value));

  client->shutdown();
  server->shutdown(std::chrono::seconds(2));
}

/**
 * @brief we create a server with a key cert pair but without ca for
 * client
 * connection must fail
 *
 */
TEST_F(grpc_test, with_cert_verify_but_without_cert) {
  std::shared_ptr<grpc_config> server_conf = std::make_shared<grpc_config>(
      "localhost:7895", true, _crt, _key, "", "", false, 60);

  std::shared_ptr<test::grpc_server> server =
      std::make_shared<test::grpc_server>(server_conf);
  server->start();

  std::shared_ptr<grpc_config> client_conf = std::make_shared<grpc_config>(
      "localhost:7895", true, "", "", "", "", false, 60);
  std::shared_ptr<test::grpc_client> client =
      std::make_shared<test::grpc_client>(client_conf);

  uint32_t value = rand();
  SPDLOG_LOGGER_INFO(glogger, "start test with value {}", value);
  client->start(value);
  ASSERT_FALSE(client->wait(value));

  client->shutdown();
  server->shutdown(std::chrono::seconds(2));
}

/**
 * @brief we create a server with a key cert pair and client does not check
 * server connection must succeed
 *
 */
TEST_F(grpc_test, without_ca_verify) {
  auto key_cert = _cert_generator->generate_cert_key_pair(
      crypto::cn_to_name_entries("localhost"), 60);
  std::string key = crypto::cert_tree::key_to_string(key_cert.second);
  std::string crt = crypto::cert_tree::cert_to_string(key_cert.first);
  std::shared_ptr<grpc_config> server_conf = std::make_shared<grpc_config>(
      "localhost:7896", true, crt, key, "", "", false, 60);

  std::shared_ptr<test::grpc_server> server =
      std::make_shared<test::grpc_server>(server_conf);
  server->start();

  std::shared_ptr<grpc_config> client_conf = std::make_shared<grpc_config>(
      "localhost:7896", grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST, "", "", "",
      "", false, 60, 120, 4096, "", nullptr);
  std::shared_ptr<test::grpc_client> client =
      std::make_shared<test::grpc_client>(client_conf);

  uint32_t value = rand();
  SPDLOG_LOGGER_INFO(glogger, "start test with value {}", value);
  client->start(value);
  ASSERT_TRUE(client->wait(value));

  client->shutdown();
  server->shutdown(std::chrono::seconds(2));
}

/**
 * @brief start a TLS server whose certificate has the common name `cn` and is
 * signed by the test CA, and a client with `client_mode` and `client_ca`
 *
 * @return true if the client exchanged a value with the server
 */
static bool exchange_with_relaxed_client(
    crypto::cert_tree& cert_generator,
    const std::string& cn,
    const std::string& endpoint,
    grpc_config::e_security_mode client_mode,
    const std::string& client_ca) {
  auto key_cert =
      cert_generator.generate_cert_key_pair(crypto::cn_to_name_entries(cn), 60);
  std::string key = crypto::cert_tree::key_to_string(key_cert.second);
  std::string crt = crypto::cert_tree::cert_to_string(key_cert.first);
  X509_free(key_cert.first);
  EVP_PKEY_free(key_cert.second);
  std::shared_ptr<grpc_config> server_conf = std::make_shared<grpc_config>(
      endpoint, true, crt, key, "", "", false, 60);

  std::shared_ptr<test::grpc_server> server =
      std::make_shared<test::grpc_server>(server_conf);
  server->start();

  std::shared_ptr<grpc_config> client_conf =
      std::make_shared<grpc_config>(endpoint, client_mode, "", "", client_ca,
                                    "", false, 60, 120, 4096, "", nullptr);
  std::shared_ptr<test::grpc_client> client =
      std::make_shared<test::grpc_client>(client_conf);

  uint32_t value = rand();
  client->start(value);
  bool ret = client->wait(value);

  client->shutdown();
  server->shutdown(std::chrono::seconds(2));
  return ret;
}

/**
 * @brief TLS_SKIP_VERIFY_HOST: a certificate of another host signed by the CA
 * is accepted
 */
TEST_F(grpc_test, skip_verify_host_accepts_other_host) {
  ASSERT_TRUE(exchange_with_relaxed_client(
      *_cert_generator, "other.host", "localhost:7897",
      grpc_config::TLS_SKIP_VERIFY_HOST, _crt));
}

/**
 * @brief TLS_SKIP_VERIFY_HOST: the CA is still verified
 */
TEST_F(grpc_test, skip_verify_host_verifies_ca) {
  auto other_ca = crypto::cert_tree::generate_self_signed_ca_key_pair(
      crypto::cn_to_name_entries("other CA"), 60);
  std::string other_ca_crt = crypto::cert_tree::cert_to_string(other_ca.first);
  X509_free(other_ca.first);
  EVP_PKEY_free(other_ca.second);
  ASSERT_FALSE(exchange_with_relaxed_client(
      *_cert_generator, "localhost", "localhost:7898",
      grpc_config::TLS_SKIP_VERIFY_HOST, other_ca_crt));
}

/**
 * @brief TLS_SKIP_VERIFY_CA: a certificate of the host signed by
 * an unknown CA is accepted
 */
TEST_F(grpc_test, skip_verify_ca_accepts_unknown_ca) {
  ASSERT_TRUE(exchange_with_relaxed_client(
      *_cert_generator, "localhost", "localhost:7899",
      grpc_config::TLS_SKIP_VERIFY_CA, ""));
}

/**
 * @brief TLS_SKIP_VERIFY_CA: the host name is still verified
 */
TEST_F(grpc_test, skip_verify_ca_verifies_host) {
  ASSERT_FALSE(exchange_with_relaxed_client(
      *_cert_generator, "other.host", "localhost:7900",
      grpc_config::TLS_SKIP_VERIFY_CA, ""));
}

/**
 * @brief TLS_SKIP_VERIFY_CA_AND_HOST: a certificate of another host signed by
 * an unknown CA is accepted
 */
TEST_F(grpc_test, skip_verify_ca_and_host_accepts_anything) {
  ASSERT_TRUE(exchange_with_relaxed_client(
      *_cert_generator, "other.host", "localhost:7901",
      grpc_config::TLS_SKIP_VERIFY_CA_AND_HOST, ""));
}
