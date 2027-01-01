/**
 * Copyright 2026 Centreon (https://www.centreon.com/)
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
 */

#include "com/centreon/engine/retention/applier/contact.hh"
#include <gtest/gtest.h>

#include "com/centreon/engine/configuration/applier/contact.hh"
#include "com/centreon/engine/configuration/applier/timeperiod.hh"
#include "com/centreon/engine/contact.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/retention/contact.hh"
#include "common/engine_conf/timeperiod_helper.hh"
#include "helper.hh"
#include "test_engine.hh"

using namespace com::centreon::engine;

class retention_contact_test : public TestEngine {
 public:
  void SetUp() override {
    init_config_state();

    configuration::applier::contact ct_aply;
    configuration::Contact ctct{new_pb_configuration_contact("admin", true)};
    ctct.set_retain_nonstatus_information(true);
    ct_aply.add_object(ctct);

    configuration::applier::timeperiod tp_aply;
    for (const char* name : {"host_tp", "service_tp"}) {
      configuration::Timeperiod tp;
      configuration::timeperiod_helper tp_hlp(&tp);
      tp.set_timeperiod_name(name);
      tp.set_alias(name);
      tp_aply.add_object(tp);
    }
  }

  void TearDown() override { deinit_config_state(); }

  /* Applies a retained contact "admin" whose notification period changes were
   * retained (MODATTR_NOTIFICATION_TIMEPERIOD), with the given values. */
  void apply_retention(const char* host_period, const char* service_period) {
    auto state = std::make_shared<retention::contact>();
    state->set("contact_name", "admin");
    const std::string modattr = std::to_string(MODATTR_NOTIFICATION_TIMEPERIOD);
    if (host_period) {
      state->set("modified_host_attributes", modattr.c_str());
      state->set("host_notification_period", host_period);
    }
    if (service_period) {
      state->set("modified_service_attributes", modattr.c_str());
      state->set("service_notification_period", service_period);
    }
    retention::list_contact lst{state};
    retention::applier::contact app;
    app.apply(pb_config, lst);
  }

  contact& admin() { return *contact::contacts["admin"]; }
};

/* Only the service notification period is retained: it is looked up under
 * its own name. */
TEST_F(retention_contact_test, service_notification_period_restored) {
  apply_retention(nullptr, "service_tp");
  ASSERT_EQ(admin().get_service_notification_period(), "service_tp");
  ASSERT_TRUE(admin().get_modified_service_attributes() &
              MODATTR_NOTIFICATION_TIMEPERIOD);
}

/* Both periods are retained with different values: each one is restored. */
TEST_F(retention_contact_test, both_notification_periods_restored) {
  apply_retention("host_tp", "service_tp");
  ASSERT_EQ(admin().get_host_notification_period(), "host_tp");
  ASSERT_EQ(admin().get_service_notification_period(), "service_tp");
}

/* A retained service period that no longer exists is dropped, even when the
 * host period exists. */
TEST_F(retention_contact_test, unknown_service_notification_period_dropped) {
  const std::string before = admin().get_service_notification_period();
  apply_retention("host_tp", "removed_tp");
  ASSERT_EQ(admin().get_host_notification_period(), "host_tp");
  ASSERT_EQ(admin().get_service_notification_period(), before);
  ASSERT_FALSE(admin().get_modified_service_attributes() &
               MODATTR_NOTIFICATION_TIMEPERIOD);
}
