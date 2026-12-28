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
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <filesystem>
#include <fstream>
#include <map>

#include "agent.grpc.pb.h"
#include "config.hh"
#include "grpc_ca_bootstrap.hh"

#include "common/crypto/cert_tree.hh"

using namespace com::centreon::agent;
using com::centreon::common::crypto::cert_tree;
using com::centreon::common::grpc::grpc_config;

namespace {

const std::string agent_token = "agent-jwt";
const std::string ca_fingerprint = "0123456789abcdef";

/**
 * @brief Write a direct-mode agent configuration with a token and a
 * fingerprint, load it and remove the file.
 *
 * @param file_name name of the configuration file, unique to the test
 * @param endpoint endpoint of the poller
 * @return the loaded configuration
 */
config load_bootstrap_config(const std::string& file_name,
                             const std::string& endpoint) {
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / file_name;
  std::ofstream f(path);
  f << R"({"endpoint":")" << endpoint << R"(",
           "encryption":"full",
           "token":")"
    << agent_token << R"(",
           "fingerprint":")"
    << ca_fingerprint << R"("})";
  f.close();
  config conf(path.string());
  std::filesystem::remove(path);
  return conf;
}

/**
 * @brief TLS credentials of a test server, from a self-signed certificate
 * generated for the test: the agent does not verify it on the CA fetch.
 */
std::shared_ptr<::grpc::ServerCredentials> make_server_credentials() {
  auto [cert, key] = cert_tree::generate_self_signed_ca_key_pair(
      com::centreon::common::crypto::cn_to_name_entries("localhost"), 60);
  std::unique_ptr<X509, decltype(&X509_free)> cert_owner(cert, X509_free);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key_owner(key,
                                                                EVP_PKEY_free);
  ::grpc::SslServerCredentialsOptions options;
  options.pem_key_cert_pairs.push_back(
      {cert_tree::key_to_string(key), cert_tree::cert_to_string(cert)});
  return ::grpc::SslServerCredentials(options);
}

/**
 * @brief CACertificateService that records the metadata of the last call.
 */
class recording_ca_service final : public CACertificateService::Service {
  mutable absl::Mutex _protect;
  std::multimap<std::string, std::string> _metadata ABSL_GUARDED_BY(_protect);

 public:
  ::grpc::Status GetCACertificate(::grpc::ServerContext* context,
                                  const CACertificateRequest*,
                                  CACertificateResponse* response) override {
    absl::MutexLock lock(_protect);
    _metadata.clear();
    for (const auto& [key, value] : context->client_metadata())
      _metadata.emplace(std::string(key.data(), key.size()),
                        std::string(value.data(), value.size()));
    response->set_certificate_pem("ca pem");
    return ::grpc::Status::OK;
  }

  std::multimap<std::string, std::string> metadata() const {
    absl::MutexLock lock(_protect);
    return _metadata;
  }
};

}  // namespace

/**
 * The CA fetch talks to a server whose certificate is not verified yet: its
 * configuration carries no token and no client credentials, only the
 * fingerprint.
 */
TEST(grpc_ca_bootstrap, ca_fetch_config_carries_no_secret) {
  config conf = load_bootstrap_config("grpc_ca_bootstrap_test_conf.json",
                                      "engine.example:4317");
  ASSERT_EQ(conf.get_token(), agent_token);

  auto fetch_conf = make_ca_fetch_grpc_config(conf);

  EXPECT_TRUE(fetch_conf->get_token().empty());
  EXPECT_TRUE(fetch_conf->get_cert().empty());
  EXPECT_TRUE(fetch_conf->get_key().empty());
  EXPECT_TRUE(fetch_conf->get_trusted_tokens()->empty());
  EXPECT_EQ(fetch_conf->get_security_mode(), grpc_config::TLS_SKIP_VERIFY_CA);
  EXPECT_EQ(fetch_conf->get_hostport(), "engine.example:4317");
  EXPECT_EQ(fetch_conf->get_ca_fingerprint(), ca_fingerprint);
}

/**
 * A GetCACertificate call made on a channel built from the CA fetch
 * configuration reaches the server with the fingerprint and without the agent
 * token.
 */
TEST(grpc_ca_bootstrap, ca_fetch_sends_no_token_to_the_server) {
  recording_ca_service service;
  int port = 0;
  ::grpc::ServerBuilder builder;
  builder.AddListeningPort("127.0.0.1:0", make_server_credentials(), &port);
  builder.RegisterService(&service);
  std::unique_ptr<::grpc::Server> server = builder.BuildAndStart();
  ASSERT_TRUE(server);
  ASSERT_GT(port, 0);

  config conf = load_bootstrap_config("grpc_ca_bootstrap_test_server.json",
                                      fmt::format("127.0.0.1:{}", port));
  ASSERT_EQ(conf.get_token(), agent_token);

  bootstrap_grpc_client client(make_ca_fetch_grpc_config(conf),
                               spdlog::default_logger());
  auto stub = CACertificateService::NewStub(client.get_channel());
  ::grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() +
                       std::chrono::seconds(10));
  context.AddMetadata("x-token", conf.get_ca_fingerprint());
  CACertificateRequest request;
  CACertificateResponse response;
  ::grpc::Status status = stub->GetCACertificate(&context, request, &response);
  server->Shutdown();

  ASSERT_TRUE(status.ok()) << status.error_message();
  const auto metadata = service.metadata();
  EXPECT_EQ(metadata.count("authorization"), 0u);
  for (const auto& [key, value] : metadata)
    EXPECT_EQ(value.find(agent_token), std::string::npos) << key;
  auto x_token = metadata.find("x-token");
  ASSERT_NE(x_token, metadata.end());
  EXPECT_EQ(x_token->second, ca_fingerprint);
}
