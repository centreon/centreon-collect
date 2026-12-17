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
#include <filesystem>
#include <fstream>

#include "config.hh"
#include "grpc_ca_bootstrap.hh"

using namespace com::centreon::agent;
using com::centreon::common::grpc::grpc_config;

static const std::string _bootstrap_config_path =
    std::filesystem::temp_directory_path() / "grpc_ca_bootstrap_test.json";

/**
 * The CA fetch talks to a server whose certificate is not verified yet: the
 * agent token must not be sent on it, only the fingerprint.
 */
TEST(grpc_ca_bootstrap, ca_fetch_config_carries_no_token) {
  ::remove(_bootstrap_config_path.c_str());
  std::ofstream f(_bootstrap_config_path);
  f << R"({"endpoint":"engine.example:4317",
           "encryption":"full",
           "token":"agent-jwt",
           "fingerprint":"0123456789abcdef"})";
  f.close();
  config conf(_bootstrap_config_path);
  ASSERT_EQ(conf.get_token(), "agent-jwt");

  auto fetch_conf = make_ca_fetch_grpc_config(conf, spdlog::default_logger());

  EXPECT_TRUE(fetch_conf->get_token().empty());
  EXPECT_EQ(fetch_conf->get_security_mode(), grpc_config::TLS_SKIP_VERIFY_CA);
  EXPECT_EQ(fetch_conf->get_hostport(), "engine.example:4317");
  EXPECT_EQ(fetch_conf->get_ca_fingerprint(), "0123456789abcdef");
  ::remove(_bootstrap_config_path.c_str());
}
