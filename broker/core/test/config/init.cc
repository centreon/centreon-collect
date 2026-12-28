/**
 * Copyright 2021 Centreon (https://www.centreon.com/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 *
 */
#include "com/centreon/broker/config/applier/init.hh"

#include <gtest/gtest.h>

#include "com/centreon/broker/config/applier/broker_state.hh"

using namespace com::centreon::broker;

/**
 *  Check that the logger configuration class can be copied properly.
 *
 *  @return 0 on success.
 */
TEST(init, init) {
  // First object.
  config::applier::init<config::applier::broker_state>(0, "test", 0);
  ASSERT_NO_THROW(config::applier::deinit());
}

class PollersConfigDir : public testing::Test {
 protected:
  config::state _conf;

 public:
  void SetUp() override {
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    _conf.poller_id(1);
    _conf.poller_name("test_poller");
    _conf.broker_name("test_broker");
    _conf.cache_directory("/tmp/ut_pollers_config_dir");
    _conf.set_bbdo_version(bbdo::bbdo_version(3, 0, 0));
    _conf.set_config_cache_dir("/tmp/ut_config_cache_dir");
  }

  void TearDown() override { config::applier::deinit(); }
};

/**
 * Given a configuration with a pollers configuration directory
 * When it is applied, then applied again as on a reload
 * Then this directory is used both times.
 */
TEST_F(PollersConfigDir, configured_directory_is_used) {
  _conf.set_pollers_config_dir("/tmp/ut_my_pollers");
  auto& st = config::applier::broker_state::instance();

  st.apply(_conf, false);
  ASSERT_EQ(st.pollers_config_dir(), "/tmp/ut_my_pollers");

  st.apply(_conf, false);
  ASSERT_EQ(st.pollers_config_dir(), "/tmp/ut_my_pollers");
}

/**
 * Given a configuration without pollers configuration directory
 * When it is applied, then applied again as on a reload
 * Then the default directory is used both times.
 */
TEST_F(PollersConfigDir, default_directory_is_kept_on_reload) {
  auto& st = config::applier::broker_state::instance();

  st.apply(_conf, false);
  ASSERT_EQ(st.pollers_config_dir(),
            "/tmp/ut_pollers_config_dir/pollers-configuration/");

  st.apply(_conf, false);
  ASSERT_EQ(st.pollers_config_dir(),
            "/tmp/ut_pollers_config_dir/pollers-configuration/");
}
