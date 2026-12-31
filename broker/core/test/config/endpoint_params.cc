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

#include "com/centreon/broker/config/endpoint_params.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker;
using namespace com::centreon::broker::config::params;

namespace {

config::endpoint make_endpoint(std::map<std::string, std::string> params) {
  config::endpoint cfg(config::endpoint::output);
  cfg.name = "my-output";
  cfg.params = std::move(params);
  return cfg;
}

/* Message of the exception thrown by f, empty if it throws nothing. */
template <typename F>
std::string error_of(F&& f) {
  try {
    f();
  } catch (const std::exception& e) {
    return e.what();
  }
  return {};
}

}  // namespace

TEST(config_endpoint_params_test, absent_keys_give_the_default) {
  const auto cfg = make_endpoint({});
  EXPECT_EQ(get_string(cfg, "key", "def"), "def");
  EXPECT_EQ(get_uint(cfg, "key", 12, "my_module"), 12u);
  EXPECT_TRUE(get_bool(cfg, "key", true, "my_module"));
  EXPECT_EQ(read_file(cfg, "key", "my_module"), "");
}

TEST(config_endpoint_params_test, values_are_read) {
  const auto cfg = make_endpoint({{"s", "text"}, {"u", "42"}, {"b", "false"}});
  EXPECT_EQ(get_string(cfg, "s", "def"), "text");
  EXPECT_EQ(get_uint(cfg, "u", 12, "my_module"), 42u);
  EXPECT_FALSE(get_bool(cfg, "b", true, "my_module"));
}

TEST(config_endpoint_params_test, errors_name_module_key_and_endpoint) {
  const auto cfg = make_endpoint(
      {{"u", "-1"}, {"b", "maybe"}, {"f", "/nonexistent/file.pem"}});
  EXPECT_EQ(error_of([&] { get_uint(cfg, "u", 0, "my_module"); }),
            "my_module: 'u' must be numeric for endpoint 'my-output'");
  EXPECT_EQ(error_of([&] { get_bool(cfg, "b", false, "my_module"); }),
            "my_module: 'b' must be a boolean for endpoint 'my-output'");
  const std::string err = error_of([&] { read_file(cfg, "f", "my_module"); });
  EXPECT_EQ(err.find("my_module: cannot read 'f' for endpoint 'my-output': "),
            0u)
      << err;
}
