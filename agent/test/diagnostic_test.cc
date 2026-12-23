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

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <grpcpp/create_channel.h>
#include <grpcpp/security/server_credentials.h>
#include <grpcpp/server_builder.h>
#include <spdlog/sinks/ostream_sink.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "agent.grpc.pb.h"
#include "agent_info.hh"
#include "diagnostic.hh"
#include "grpc_ca_bootstrap.hh"

#include "common/crypto/base64.hh"
#include "common/crypto/cert_tree.hh"

using namespace com::centreon::agent;
using com::centreon::common::crypto::cert_tree;

namespace {

/**
 * @brief CA and server certificate generated for the tests, CN=localhost
 */
struct test_pki {
  std::string ca;
  std::string ca_fingerprint;
  std::string server_cert;
  std::string server_key;

  explicit test_pki(const std::string& ca_cn) {
    auto [ca_cert, ca_key] = cert_tree::generate_self_signed_ca_key_pair(
        com::centreon::common::crypto::cn_to_name_entries(ca_cn), 60);
    cert_tree tree(ca_cert, ca_key);
    auto [cert, key] = tree.generate_cert_key_pair(
        com::centreon::common::crypto::cn_to_name_entries("localhost"), 60);
    ca = cert_tree::cert_to_string(ca_cert);
    ca_fingerprint = cert_tree::cert_sha(ca_cert);
    server_cert = cert_tree::cert_to_string(cert);
    server_key = cert_tree::key_to_string(key);
    X509_free(cert);
    EVP_PKEY_free(key);
    X509_free(ca_cert);
    EVP_PKEY_free(ca_key);
  }
};

const test_pki& pki() {
  static test_pki ret("diagnostic test CA");
  return ret;
}

const test_pki& other_pki() {
  static test_pki ret("other diagnostic test CA");
  return ret;
}

/**
 * @brief Engine stand-in for the direct mode: answers AgentInfo with a
 * configuration of `nb_services` services, and serves the CA.
 */
class fake_engine : public AgentService::Service,
                    public CACertificateService::Service {
  unsigned _nb_services;
  std::unique_ptr<::grpc::Server> _server;
  int _port = 0;

 public:
  fake_engine(unsigned nb_services, bool tls) : _nb_services(nb_services) {
    std::shared_ptr<::grpc::ServerCredentials> creds;
    if (tls) {
      ::grpc::SslServerCredentialsOptions ssl_opts;
      ssl_opts.pem_key_cert_pairs.push_back(
          {pki().server_key, pki().server_cert});
      creds = ::grpc::SslServerCredentials(ssl_opts);
    } else {
      creds = ::grpc::InsecureServerCredentials();
    }
    ::grpc::ServerBuilder builder;
    builder.AddListeningPort("localhost:0", creds, &_port);
    builder.RegisterService(static_cast<AgentService::Service*>(this));
    builder.RegisterService(static_cast<CACertificateService::Service*>(this));
    _server = builder.BuildAndStart();
  }

  ~fake_engine() override {
    _server->Shutdown(std::chrono::system_clock::now() +
                      std::chrono::seconds(1));
  }

  int port() const { return _port; }

  ::grpc::Status Export(
      ::grpc::ServerContext*,
      ::grpc::ServerReaderWriter<MessageToAgent, MessageFromAgent>* stream)
      override {
    MessageFromAgent from_agent;
    if (!stream->Read(&from_agent) || !from_agent.has_init()) {
      return ::grpc::Status(::grpc::StatusCode::INVALID_ARGUMENT, "no init");
    }
    MessageToAgent to_agent;
    AgentConfiguration* conf = to_agent.mutable_config();
    for (unsigned i = 0; i < _nb_services; ++i) {
      conf->add_services()->set_service_description(fmt::format("serv{}", i));
    }
    stream->Write(to_agent);
    while (stream->Read(&from_agent)) {
    }
    return ::grpc::Status::OK;
  }

  ::grpc::Status GetCACertificate(::grpc::ServerContext*,
                                  const CACertificateRequest*,
                                  CACertificateResponse* response) override {
    response->set_certificate_pem(pki().ca);
    return ::grpc::Status::OK;
  }
};

/**
 * @brief port with nothing listening on it
 */
int free_port() {
  asio::io_context io_context;
  asio::ip::tcp::acceptor acceptor(
      io_context, asio::ip::tcp::endpoint(asio::ip::tcp::v4(), 0));
  return acceptor.local_endpoint().port();
}

/**
 * @brief JWT accepted by common::crypto::jwt, not signed
 */
std::string make_token(const std::string& exp) {
  using com::centreon::common::crypto::base64_encode;
  return base64_encode(R"({"alg":"HS256","typ":"JWT"})") + "." +
         base64_encode(fmt::format(R"({{"exp":{},"iat":1000}})", exp)) +
         ".signature";
}

/**
 * @brief Engine stand-in for the reverse mode: calls Import with `token`,
 * and answers AgentInfo with `nb_services` services. With `conf_before_init`,
 * it first sends an empty configuration without waiting for AgentInfo, as
 * Engine does when it starts.
 */
void engine_import(int port,
                   const std::string& token,
                   unsigned nb_services,
                   bool conf_before_init) {
  auto channel = ::grpc::CreateChannel(fmt::format("localhost:{}", port),
                                       ::grpc::InsecureChannelCredentials());
  auto deadline = std::chrono::system_clock::now() + std::chrono::seconds(10);
  if (!channel->WaitForConnected(deadline)) {
    return;
  }
  auto stub = ReversedAgentService::NewStub(channel);
  ::grpc::ClientContext context;
  context.set_deadline(deadline);
  context.AddMetadata("authorization", "Bearer " + token);
  auto stream = stub->Import(&context);
  if (conf_before_init) {
    MessageToAgent empty;
    empty.mutable_config();
    stream->Write(empty);
    // let the agent handle it before the complete configuration
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  MessageFromAgent from_agent;
  if (stream->Read(&from_agent) && from_agent.has_init()) {
    MessageToAgent to_agent;
    AgentConfiguration* conf = to_agent.mutable_config();
    for (unsigned i = 0; i < nb_services; ++i) {
      conf->add_services()->set_service_description(fmt::format("serv{}", i));
    }
    stream->Write(to_agent);
    while (stream->Read(&from_agent)) {
    }
  }
  stream->Finish();
}

}  // namespace

class diagnostic_test : public ::testing::Test {
 protected:
  std::filesystem::path _dir;
  std::ostringstream _report_content;
  std::shared_ptr<spdlog::logger> _report;
  std::shared_ptr<spdlog::logger> _details;
  diagnostic::options _options;

  static void SetUpTestSuite() { read_os_version(); }

  void SetUp() override {
    _dir = std::filesystem::temp_directory_path() /
           fmt::format(
               "diagnostic_test_{}_{}",
               ::testing::UnitTest::GetInstance()->current_test_info()->name(),
               std::chrono::system_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(_dir);
    _report = std::make_shared<spdlog::logger>(
        "diagnostic_report",
        std::make_shared<spdlog::sinks::ostream_sink_mt>(_report_content));
    _report->set_pattern("%v");
    _details = spdlog::default_logger();
    // Windows reports a refusal after about 2s
    _options.connect = std::chrono::seconds(5);
    _options.exchange = std::chrono::seconds(5);
    _options.incoming_connection = std::chrono::seconds(10);
    _options.empty_configuration = std::chrono::seconds(2);
    _options.bootstrap_ca_path = _dir / "cma-ca.crt";
    // the tests create their files with the account that runs them
    _options.account = service_account::current_user();
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(_dir, ec);
  }

  std::filesystem::path write_file(const std::string& name,
                                   const std::string& content) {
    std::filesystem::path path = _dir / name;
    std::ofstream f(path);
    f << content;
    return path;
  }

  /**
   * @brief write the JSON configuration from its members (without braces)
   */
  std::filesystem::path write_config(const std::string& members) {
    return write_file("centagent.json",
                      "{\"host\":\"diag-host\"," + members + "}");
  }

  bool run(const std::filesystem::path& config_path) {
    config conf(config::json_file, config_path.string());
    conf.read_custom_checks();
    diagnostic diag(conf, {config_path.string()}, _report, _details, _options);
    return diag.run();
  }

  std::string report() const { return _report_content.str(); }
};

TEST_F(diagnostic_test, connection_refused) {
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no")", free_port()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("refused: nothing is listening"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, plain_text_success) {
  fake_engine engine(2, false);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no")", engine.port()));
  ASSERT_TRUE(run(conf)) << report();
  ASSERT_NE(report().find("configuration received from Engine: 2 checks"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, host_not_configured) {
  fake_engine engine(0, false);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no")", engine.port()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("the host diag-host is not configured in Centreon"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_on_server_only) {
  fake_engine engine(2, true);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no")", engine.port()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("TLS is activated on the server"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_on_agent_only) {
  fake_engine engine(2, false);
  auto ca = write_file("ca.crt", pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("doesn't accept a TLS connection"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_success) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}")",
      engine.port(), ca.generic_string()));
  ASSERT_TRUE(run(conf)) << report();
  ASSERT_NE(report().find("the server certificate is verified"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_unknown_ca) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("the server certificate is not certified by"),
            std::string::npos)
      << report();
  // the exchange is still tried to report the next problems
  ASSERT_NE(report().find("configuration received from Engine"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_host_not_in_certificate) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"127.0.0.1:{}","encryption":"full","ca_certificate":"{}")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("127.0.0.1 is not in the server certificate"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_insecure_ca_name_not_in_certificate) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"insecure","ca_certificate":"{}","ca_name":"wrong.name")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("ca_name wrong.name is not in the server certificate "
                          "(subject or alternative names) => set ca_name to a "
                          "name of the certificate"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_insecure_ca_name_and_unknown_ca) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"insecure","ca_certificate":"{}","ca_name":"wrong.name")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("the server certificate is not certified by"),
            std::string::npos)
      << report();
  ASSERT_NE(report().find("ca_name wrong.name can only be checked once the "
                          "server certificate is certified by the CA"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test,
       tls_insecure_ca_name_not_in_certificate_after_download) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"insecure","ca_certificate":"{}","ca_name":"wrong.name","fingerprint":"{}")",
      engine.port(), ca.generic_string(), pki().ca_fingerprint));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("matches the fingerprint"), std::string::npos)
      << report();
  ASSERT_NE(report().find("ca_name wrong.name is not in the server certificate "
                          "(subject or alternative names)"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, tls_unknown_ca_and_host_not_in_certificate) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"127.0.0.1:{}","encryption":"full","ca_certificate":"{}")",
      engine.port(), ca.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("is not certified by the configured CA and "
                          "127.0.0.1 is not in it"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, fingerprint_downloads_ca_in_memory) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}","fingerprint":"{}")",
      engine.port(), ca.generic_string(), pki().ca_fingerprint));
  ASSERT_TRUE(run(conf)) << report();
  ASSERT_NE(report().find("matches the fingerprint"), std::string::npos)
      << report();
  ASSERT_NE(report().find("TLS connection established with the downloaded CA"),
            std::string::npos)
      << report();
  // nothing is persisted
  ASSERT_FALSE(std::filesystem::exists(_options.bootstrap_ca_path));
  ASSERT_EQ(read_file_content(ca, _details), other_pki().ca);
}

TEST_F(diagnostic_test, fingerprint_mismatch) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}","fingerprint":"{}")",
      engine.port(), ca.generic_string(), other_pki().ca_fingerprint));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("does not match the fingerprint"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, fingerprint_ca_not_writable) {
  fake_engine engine(2, true);
  auto ca = write_file("ca.crt", other_pki().ca);
  // a regular file can't hold a directory
  auto not_a_dir = write_file("not_a_dir", "");
  _options.bootstrap_ca_path = not_a_dir / "cma-ca.crt";
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"full","ca_certificate":"{}","fingerprint":"{}")",
      engine.port(), ca.generic_string(), pki().ca_fingerprint));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("can't write the CA downloaded with the fingerprint"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, expired_token) {
  auto conf = write_config(
      fmt::format(R"("endpoint":"localhost:{}","encryption":"no","token":"{}")",
                  free_port(), make_token("1000")));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("the token of the agent expired"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, custom_check_file_missing) {
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","custom_check_file":"{}")",
      free_port(), (_dir / "missing.ini").generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("is not readable by the account"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, custom_check_program_missing) {
  std::filesystem::path program = _dir / "missing_program";
  auto custom = write_file(
      "custom.ini", fmt::format("my_check={} arg\n", program.generic_string()));
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","custom_check_file":"{}")",
      free_port(), custom.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("custom check my_check"), std::string::npos)
      << report();
  ASSERT_NE(report().find("does not exist"), std::string::npos) << report();
}

TEST_F(diagnostic_test, log_file_not_writable) {
  auto not_a_dir = write_file("not_a_dir", "");
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","log_type":"file","log_file":"{}")",
      free_port(), (not_a_dir / "centagent.log").generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("can't write its log file"), std::string::npos)
      << report();
}

#ifndef _WIN32
/**
 * the rights come from the mode bits, root ignores them
 */
TEST_F(diagnostic_test, custom_check_file_mode_not_readable) {
  if (geteuid() == 0) {
    GTEST_SKIP() << "root reads any file";
  }
  auto custom = write_file("custom.ini", "my_check=/bin/true\n");
  std::filesystem::permissions(custom, std::filesystem::perms::owner_write);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","custom_check_file":"{}")",
      free_port(), custom.generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("can't read " + custom.string() + " (owner"),
            std::string::npos)
      << report();
  ASSERT_NE(report().find("mode 0200)"), std::string::npos) << report();
}

TEST_F(diagnostic_test, custom_check_program_not_executable) {
  auto program = write_file("program.sh", "#!/bin/sh\n");
  std::filesystem::permissions(
      program,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  auto custom = write_file(
      "custom.ini", fmt::format("my_check={} arg\n", program.generic_string()));
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","custom_check_file":"{}")",
      free_port(), custom.generic_string()));
  run(conf);
  ASSERT_NE(report().find("can't be run by the account"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, log_directory_mode_not_writable) {
  if (geteuid() == 0) {
    GTEST_SKIP() << "root writes in any directory";
  }
  std::filesystem::path log_dir = _dir / "log";
  std::filesystem::create_directories(log_dir);
  std::filesystem::permissions(log_dir, std::filesystem::perms::owner_read |
                                            std::filesystem::perms::owner_exec);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","log_type":"file","log_file":"{}")",
      free_port(), (log_dir / "centagent.log").generic_string()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("can't create files in " + log_dir.string()),
            std::string::npos)
      << report();
  std::filesystem::permissions(log_dir, std::filesystem::perms::owner_all);
}
#endif

TEST_F(diagnostic_test, reverse_port_busy) {
  asio::io_context io_context;
  asio::ip::tcp::acceptor busy(io_context,
                               asio::ip::tcp::endpoint(asio::ip::tcp::v4(), 0));
  auto conf = write_config(fmt::format(
      R"("endpoint":"0.0.0.0:{}","encryption":"no","reversed_grpc_streaming":true)",
      busy.local_endpoint().port()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("the agent can't listen on"), std::string::npos)
      << report();
}

TEST_F(diagnostic_test, reverse_nothing_connects) {
  _options.incoming_connection = std::chrono::seconds(1);
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","reversed_grpc_streaming":true)",
      free_port()));
  ASSERT_FALSE(run(conf));
  ASSERT_NE(report().find("nothing has tried to connect to the agent"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, reverse_success) {
  int port = free_port();
  std::string token = make_token("null");
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","reversed_grpc_streaming":true,"token":"{}")",
      port, token));
  std::thread engine(engine_import, port, token, 1, false);
  bool success = run(conf);
  engine.join();
  ASSERT_TRUE(success) << report();
  ASSERT_NE(report().find("connection from Engine accepted"), std::string::npos)
      << report();
  ASSERT_NE(report().find("configuration received from Engine: 1 checks"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, reverse_empty_configuration_before_agent_info) {
  int port = free_port();
  std::string token = make_token("null");
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","reversed_grpc_streaming":true,"token":"{}")",
      port, token));
  std::thread engine(engine_import, port, token, 1, true);
  bool success = run(conf);
  engine.join();
  ASSERT_TRUE(success) << report();
  ASSERT_NE(report().find("configuration received from Engine: 1 checks"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, reverse_host_not_configured) {
  int port = free_port();
  std::string token = make_token("null");
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","reversed_grpc_streaming":true,"token":"{}")",
      port, token));
  std::thread engine(engine_import, port, token, 0, false);
  bool success = run(conf);
  engine.join();
  ASSERT_FALSE(success);
  ASSERT_NE(report().find("the host diag-host is not configured in Centreon"),
            std::string::npos)
      << report();
}

TEST_F(diagnostic_test, reverse_token_refused) {
  int port = free_port();
  auto conf = write_config(fmt::format(
      R"("endpoint":"localhost:{}","encryption":"no","reversed_grpc_streaming":true,"token":"{}")",
      port, make_token("null")));
  std::thread engine(engine_import, port, make_token("4000000000"), 1, false);
  bool success = run(conf);
  engine.join();
  ASSERT_FALSE(success);
  ASSERT_NE(report().find("refused its token"), std::string::npos) << report();
}

TEST(diagnostic_tcp, refused) {
  std::string error;
  // Windows reports a refusal after about 2s
  ASSERT_EQ(diagnostic::tcp_connect(fmt::format("localhost:{}", free_port()),
                                    std::chrono::seconds(5), error),
            diagnostic::e_tcp_result::refused);
}

TEST(diagnostic_tcp, connected) {
  asio::io_context io_context;
  asio::ip::tcp::acceptor acceptor(
      io_context, asio::ip::tcp::endpoint(asio::ip::tcp::v4(), 0));
  std::string error;
  ASSERT_EQ(diagnostic::tcp_connect(
                fmt::format("127.0.0.1:{}", acceptor.local_endpoint().port()),
                std::chrono::seconds(2), error),
            diagnostic::e_tcp_result::connected);
}
