/*
 * Copyright 2017-2019,2023 Centreon (https://www.centreon.com/)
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
#include <gtest/gtest.h>
#include "../../timeperiod/utils.hh"
#include "com/centreon/engine/commands/connector.hh"
#include "com/centreon/engine/configuration/applier/command.hh"
#include "com/centreon/engine/configuration/applier/connector.hh"
#include "com/centreon/engine/configuration/applier/state.hh"
#include "com/centreon/engine/globals.hh"
#include "common/engine_conf/connector_helper.hh"
#include "helper.hh"

using namespace com::centreon;
using namespace com::centreon::engine;
using namespace com::centreon::engine::configuration;
using namespace com::centreon::engine::configuration::applier;

class ApplierPbConnector : public ::testing::Test {
 public:
  void SetUp() override { init_config_state(); }

  void TearDown() override { deinit_config_state(); }
};

// Given a connector applier
// And a configuration connector just with a name
// Then the applier add_object adds the connector in the configuration set
// and in the connectors map.
TEST_F(ApplierPbConnector, PbUnusableConnectorFromConfig) {
  configuration::applier::connector aply;
  configuration::Connector cnn;
  configuration::connector_helper cnn_hlp(&cnn);
  cnn.set_connector_name("connector");
  aply.add_object(cnn);
  ASSERT_EQ(commands::connector::connectors.size(), 1u);
}

// Given a connector applier already applied
// When the connector is modified from the configuration,
// Then the modify_object() method updated correctly the connector.
TEST_F(ApplierPbConnector, PbModifyConnector) {
  configuration::applier::connector aply;
  configuration::Connector cnn;
  configuration::connector_helper cnn_hlp(&cnn);
  cnn.set_connector_name("connector");
  cnn.set_connector_line("perl");

  aply.add_object(cnn);

  cnn.set_connector_line("date");
  configuration::Connector* old = &pb_config.mutable_connectors()->at(0);
  aply.modify_object(old, cnn);

  connector_map::iterator found_con =
      commands::connector::connectors.find("connector");
  ASSERT_FALSE(found_con == commands::connector::connectors.end());
  ASSERT_FALSE(!found_con->second);

  ASSERT_EQ(found_con->second->get_name(), "connector");
  ASSERT_EQ(found_con->second->get_command_line(), "date");
}

// Given simple connector applier already applied
// When the connector is removed from the configuration,
// Then the connector is totally removed.
TEST_F(ApplierPbConnector, PbRemoveConnector) {
  configuration::applier::connector aply;
  configuration::Connector cnn;
  configuration::connector_helper cnn_hlp(&cnn);
  cnn.set_connector_name("connector");
  cnn.set_connector_line("echo 1");

  aply.add_object(cnn);
  aply.remove_object(0);
  ASSERT_TRUE(pb_config.connectors().size() == 0);
  ASSERT_TRUE(commands::connector::connectors.size() == 0);
}

// Given a configuration whose connector line uses a user macro
// When the configuration is applied, then reloaded with another value of the
// user macro and another connector line
// Then the connector line is expanded with the user macros of the
// configuration being applied.
TEST_F(ApplierPbConnector, PbConnectorLineWithUserMacro) {
  configuration::State cfg;
  cfg.CopyFrom(pb_config);
  (*cfg.mutable_users())["USER3"] = "/usr/lib/centreon-connector";
  configuration::Connector* cnn = cfg.add_connectors();
  configuration::connector_helper cnn_hlp(cnn);
  cnn->set_connector_name("connector");
  cnn->set_connector_line("$USER3$/centreon_connector_perl --log-file=a.log");

  configuration::error_cnt err;
  configuration::applier::state::instance().apply(cfg, err);

  auto found = commands::connector::connectors.find("connector");
  ASSERT_NE(found, commands::connector::connectors.end());
  ASSERT_EQ(found->second->get_command_line(),
            "/usr/lib/centreon-connector/centreon_connector_perl "
            "--log-file=a.log");

  (*cfg.mutable_users())["USER3"] = "/opt/connector";
  cfg.mutable_connectors(0)->set_connector_line(
      "$USER3$/centreon_connector_perl --log-file=b.log");
  configuration::applier::state::instance().apply(cfg, err);

  found = commands::connector::connectors.find("connector");
  ASSERT_NE(found, commands::connector::connectors.end());
  ASSERT_EQ(found->second->get_command_line(),
            "/opt/connector/centreon_connector_perl --log-file=b.log");
}
