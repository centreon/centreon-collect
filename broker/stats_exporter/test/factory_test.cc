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

#include "com/centreon/broker/stats_exporter/factory.hh"

#include <gtest/gtest.h>

#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using com::centreon::exceptions::msg_fmt;

namespace {

config::endpoint make_cfg(const std::map<std::string, std::string>& params) {
  config::endpoint cfg(config::endpoint::io_type::output);
  cfg.name = "stats-export";
  cfg.type = "stats_exporter";
  cfg.params["endpoint"] = "localhost:4317";
  for (const auto& [k, v] : params)
    cfg.params[k] = v;
  return cfg;
}

/* The message of the exception thrown by parse_config, empty if none. */
std::string error_of(const config::endpoint& cfg) {
  try {
    factory::parse_config(cfg);
  } catch (const msg_fmt& e) {
    return e.what();
  }
  return {};
}

}  // namespace

TEST(stats_exporter_factory_test, recognises_its_type) {
  factory f;
  auto cfg = make_cfg({});
  EXPECT_TRUE(f.has_endpoint(cfg, nullptr));
  cfg.type = "otlp";
  EXPECT_FALSE(f.has_endpoint(cfg, nullptr));
}

TEST(stats_exporter_factory_test, defaults) {
  auto conf = factory::parse_config(make_cfg({}));
  EXPECT_EQ(conf->grpc->get_hostport(), "localhost:4317");
  EXPECT_FALSE(conf->grpc->is_crypted());
  EXPECT_EQ(conf->export_interval, 30u);
  EXPECT_EQ(conf->export_timeout, 10u);
  EXPECT_EQ(conf->stale_after, 90u);
  EXPECT_EQ(conf->forget_after, 7u * 24 * 3600);
}

TEST(stats_exporter_factory_test, values_are_read) {
  auto conf = factory::parse_config(make_cfg({{"export_interval", "15"},
                                              {"export_timeout", "5"},
                                              {"stale_after", "120"},
                                              {"forget_after", "0"}}));
  EXPECT_EQ(conf->export_interval, 15u);
  EXPECT_EQ(conf->export_timeout, 5u);
  EXPECT_EQ(conf->stale_after, 120u);
  EXPECT_EQ(conf->forget_after, 0u);
}

TEST(stats_exporter_factory_test, endpoint_is_required) {
  auto cfg = make_cfg({});
  cfg.params.erase("endpoint");
  std::string e = error_of(cfg);
  EXPECT_NE(e.find("'endpoint'"), std::string::npos) << e;
  EXPECT_NE(e.find("stats-export"), std::string::npos) << e;
}

TEST(stats_exporter_factory_test, invalid_values_name_the_key) {
  for (const char* key : {"export_interval", "export_timeout", "stale_after"}) {
    std::string e = error_of(make_cfg({{key, "soon"}}));
    EXPECT_NE(e.find(key), std::string::npos) << e;
    EXPECT_NE(e.find("stats_exporter"), std::string::npos) << e;
    e = error_of(make_cfg({{key, "0"}}));
    EXPECT_NE(e.find(key), std::string::npos) << key << ": " << e;
  }
}

TEST(stats_exporter_factory_test, missing_tls_file_is_an_error) {
  std::string e = error_of(make_cfg(
      {{"encryption", "true"}, {"certificate", "/nonexistent/cert.pem"}}));
  EXPECT_NE(e.find("certificate"), std::string::npos) << e;
}

TEST(stats_exporter_factory_test, cache_is_always_enabled) {
  factory f;
  auto cfg = make_cfg({});
  cfg.cache_enabled = false;
  f.set_default_values(cfg);
  EXPECT_TRUE(cfg.cache_enabled);
}
