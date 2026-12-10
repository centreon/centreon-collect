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
#include <sstream>

#include "com/centreon/broker/neb/cbmod.hh"
#include "com/centreon/engine/bam_virtual_host.hh"
#include "com/centreon/engine/comment.hh"
#include "com/centreon/engine/configuration/applier/command.hh"
#include "com/centreon/engine/configuration/applier/host.hh"
#include "com/centreon/engine/configuration/applier/service.hh"
#include "com/centreon/engine/downtimes/downtime_manager.hh"
#include "com/centreon/engine/downtimes/service_downtime.hh"
#include "com/centreon/engine/events/loop.hh"
#include "com/centreon/engine/host.hh"
#include "com/centreon/engine/retention/applier/comment.hh"
#include "com/centreon/engine/retention/applier/downtime.hh"
#include "com/centreon/engine/service.hh"
#include "common/engine_conf/command_helper.hh"
#include "common/engine_conf/host_helper.hh"
#include "common/engine_conf/service_helper.hh"
#include "helper.hh"

using namespace com::centreon;
using namespace com::centreon::engine;
using com::centreon::broker::neb::cbmod;

/* host::find_host() and service::find_service() resolve the BAM virtual host
 * '_Module_BAM_<id>' with either the 'poller_id' key (1 here) or the Broker
 * uid (1001 here). */
class bam_virtual_host_test : public ::testing::Test {
 public:
  void SetUp() override {
    init_config_state();
    bam_virtual_host::set_poller_ids(1, 1001);
  }

  void TearDown() override {
    bam_virtual_host::set_poller_ids(0, 0);
    comment::comments.clear();
    downtimes::downtime_manager::instance().clear_scheduled_downtimes();
    deinit_config_state();
    events::loop::instance().clear();
  }

  /* Creates the host 'host_name' with the service 'ba_1'. */
  void create_bam_host(const std::string& host_name) {
    configuration::applier::command cmd_aply;
    configuration::applier::host hst_aply;
    configuration::applier::service svc_aply;

    configuration::Command cmd;
    configuration::command_helper cmd_hlp(&cmd);
    cmd.set_command_name("cmd");
    cmd.set_command_line("/usr/bin/echo 1");
    cmd_aply.add_object(cmd);

    configuration::Host hst;
    configuration::host_helper hst_hlp(&hst);
    hst.set_host_name(host_name);
    hst.set_address("127.0.0.1");
    hst.set_host_id(12);
    hst.set_check_command("cmd");
    hst_hlp.set_default_values();
    hst_aply.add_object(hst);

    configuration::Service svc;
    configuration::service_helper svc_hlp(&svc);
    svc.set_host_name(host_name);
    svc.set_service_description("ba_1");
    svc.set_service_id(25);
    svc.set_host_id(12);
    svc.set_check_command("cmd");
    svc_hlp.set_default_values();
    svc_aply.add_object(svc);
  }

  /* Schedules a downtime on the host 12, or on its service 25 when
   * 'on_service' is set, starting in one hour. */
  void schedule_bam_downtime(bool on_service) {
    time_t now = time(nullptr);
    uint64_t downtime_id;
    ASSERT_EQ(downtimes::downtime_manager::instance().schedule_downtime(
                  on_service ? downtimes::downtime::service_downtime
                             : downtimes::downtime::host_downtime,
                  12, on_service ? 25 : 0, now, "admin", "bam", now + 3600,
                  now + 7200, true, 0, 3600, &downtime_id),
              OK);
  }
};

TEST_F(bam_virtual_host_test, exact_name) {
  create_bam_host("_Module_BAM_1");
  std::shared_ptr<host> hst = host::find_host("_Module_BAM_1");
  ASSERT_TRUE(hst);
  ASSERT_EQ(hst->name(), "_Module_BAM_1");
  ASSERT_TRUE(service::find_service("_Module_BAM_1", "ba_1"));
}

TEST_F(bam_virtual_host_test, uid_name_finds_poller_id_host) {
  create_bam_host("_Module_BAM_1");
  std::shared_ptr<host> hst = host::find_host("_Module_BAM_1001");
  ASSERT_TRUE(hst);
  ASSERT_EQ(hst->name(), "_Module_BAM_1");
  std::shared_ptr<service> svc =
      service::find_service("_Module_BAM_1001", "ba_1");
  ASSERT_TRUE(svc);
  ASSERT_EQ(svc->get_hostname(), "_Module_BAM_1");
}

TEST_F(bam_virtual_host_test, poller_id_name_finds_uid_host) {
  create_bam_host("_Module_BAM_1001");
  std::shared_ptr<host> hst = host::find_host("_Module_BAM_1");
  ASSERT_TRUE(hst);
  ASSERT_EQ(hst->name(), "_Module_BAM_1001");
  std::shared_ptr<service> svc = service::find_service("_Module_BAM_1", "ba_1");
  ASSERT_TRUE(svc);
  ASSERT_EQ(svc->get_hostname(), "_Module_BAM_1001");
}

TEST_F(bam_virtual_host_test, other_names_are_not_resolved) {
  create_bam_host("_Module_BAM_1");
  ASSERT_FALSE(host::find_host("_Module_BAM_7"));
  ASSERT_FALSE(host::find_host("_Module_BAM_x"));
  ASSERT_FALSE(host::find_host("_Module_BAM_"));
  ASSERT_FALSE(host::find_host("host_1001"));
  ASSERT_FALSE(service::find_service("_Module_BAM_7", "ba_1"));
  ASSERT_FALSE(service::find_service("_Module_BAM_1001", "ba_2"));
}

TEST_F(bam_virtual_host_test, equal_ids_no_fallback) {
  create_bam_host("_Module_BAM_1");
  bam_virtual_host::set_poller_ids(1, 1);
  ASSERT_FALSE(host::find_host("_Module_BAM_1001"));
  ASSERT_FALSE(service::find_service("_Module_BAM_1001", "ba_1"));
  ASSERT_TRUE(host::find_host("_Module_BAM_1"));
}

TEST_F(bam_virtual_host_test, fallback_without_cbmod) {
  create_bam_host("_Module_BAM_1");
  auto saved = std::move(cbm);
  bool host_found = static_cast<bool>(host::find_host("_Module_BAM_1001"));
  bool service_found =
      static_cast<bool>(service::find_service("_Module_BAM_1001", "ba_1"));
  cbm = std::move(saved);
  ASSERT_TRUE(host_found);
  ASSERT_TRUE(service_found);
}

TEST_F(bam_virtual_host_test, get_host_id_uid_name) {
  create_bam_host("_Module_BAM_1");
  ASSERT_EQ(get_host_id("_Module_BAM_1"), 12u);
  ASSERT_EQ(get_host_id("_Module_BAM_1001"), 12u);
  ASSERT_EQ(get_host_id("_Module_BAM_7"), 0u);
}

TEST_F(bam_virtual_host_test, get_host_and_service_id_found) {
  create_bam_host("_Module_BAM_1");
  std::pair<uint64_t, uint64_t> expected{12, 25};
  ASSERT_EQ(get_host_and_service_id("_Module_BAM_1", "ba_1"), expected);
  ASSERT_EQ(get_host_and_service_id("_Module_BAM_1001", "ba_1"), expected);
  ASSERT_EQ(get_service_id("_Module_BAM_1001", "ba_1"), 25u);
}

TEST_F(bam_virtual_host_test, get_host_and_service_id_unknown) {
  create_bam_host("_Module_BAM_1");
  std::pair<uint64_t, uint64_t> expected{0, 0};
  ASSERT_EQ(get_host_and_service_id("_Module_BAM_7", "ba_1"), expected);
  ASSERT_EQ(get_host_and_service_id("_Module_BAM_1", "ba_2"), expected);
  ASSERT_EQ(get_service_id("unknown_host", "unknown_svc"), 0u);
}

/* The retention file names the BAM virtual host with the other id than the
 * Engine configuration. */
TEST_F(bam_virtual_host_test, retention_comments_uid_name) {
  create_bam_host("_Module_BAM_1");
  retention::list_comment lst;
  for (auto type : {retention::comment::host, retention::comment::service}) {
    auto obj = std::make_shared<retention::comment>(type);
    obj->set("host_name", "_Module_BAM_1001");
    if (type == retention::comment::service)
      obj->set("service_description", "ba_1");
    obj->set("author", "admin");
    obj->set("comment_data", "bam");
    obj->set("comment_id", type == retention::comment::host ? "1" : "2");
    obj->set("entry_type", "1");
    obj->set("persistent", "1");
    lst.push_back(obj);
  }
  retention::applier::comment().apply(lst);

  ASSERT_EQ(comment::comments.size(), 2u);
  ASSERT_EQ(comment::comments[1]->get_host_id(), 12u);
  ASSERT_EQ(comment::comments[1]->get_service_id(), 0u);
  ASSERT_EQ(comment::comments[2]->get_host_id(), 12u);
  ASSERT_EQ(comment::comments[2]->get_service_id(), 25u);
}

TEST_F(bam_virtual_host_test, retention_comment_unknown_host_ignored) {
  create_bam_host("_Module_BAM_1");
  auto obj = std::make_shared<retention::comment>(retention::comment::service);
  obj->set("host_name", "_Module_BAM_7");
  obj->set("service_description", "ba_1");
  obj->set("comment_id", "1");
  obj->set("entry_type", "1");
  obj->set("persistent", "1");
  retention::applier::comment().apply({obj});
  ASSERT_TRUE(comment::comments.empty());
}

TEST_F(bam_virtual_host_test, retention_downtimes_poller_id_name) {
  create_bam_host("_Module_BAM_1001");
  time_t now = time(nullptr);
  std::string start = std::to_string(now + 3600);
  std::string end = std::to_string(now + 7200);
  retention::list_downtime lst;
  for (auto type : {retention::downtime::host, retention::downtime::service}) {
    auto obj = std::make_shared<retention::downtime>(type);
    obj->set("host_name", "_Module_BAM_1");
    if (type == retention::downtime::service)
      obj->set("service_description", "ba_1");
    obj->set("author", "admin");
    obj->set("comment", "bam");
    obj->set("downtime_id", type == retention::downtime::host ? "1" : "2");
    obj->set("start_time", start.c_str());
    obj->set("end_time", end.c_str());
    obj->set("duration", "3600");
    obj->set("fixed", "1");
    lst.push_back(obj);
  }
  retention::applier::downtime::apply(lst);

  const auto& downtimes =
      downtimes::downtime_manager::instance().get_scheduled_downtimes();
  ASSERT_EQ(downtimes.size(), 2u);
  for (const auto& [start_time, dt] : downtimes) {
    ASSERT_EQ(dt->host_id(), 12u);
    if (dt->get_type() == downtimes::downtime::service_downtime) {
      ASSERT_EQ(std::static_pointer_cast<downtimes::service_downtime>(dt)
                    ->service_id(),
                25u);
    }
  }
}

TEST_F(bam_virtual_host_test, retention_downtime_unknown_service_ignored) {
  create_bam_host("_Module_BAM_1");
  time_t now = time(nullptr);
  auto obj =
      std::make_shared<retention::downtime>(retention::downtime::service);
  obj->set("host_name", "_Module_BAM_1001");
  obj->set("service_description", "ba_2");
  obj->set("downtime_id", "1");
  obj->set("start_time", std::to_string(now + 3600).c_str());
  obj->set("end_time", std::to_string(now + 7200).c_str());
  obj->set("duration", "3600");
  obj->set("fixed", "1");
  retention::applier::downtime::apply({obj});
  ASSERT_TRUE(downtimes::downtime_manager::instance()
                  .get_scheduled_downtimes()
                  .empty());
}

/* Tests of bam_virtual_host and cbmod::read_poller_ids() alone: the ids are
 * reset and the Broker configuration file removed even when a test fails. */
class bam_virtual_host_ids_test : public ::testing::Test {
 protected:
  std::filesystem::path _broker_config;

 public:
  void SetUp() override {
    _broker_config =
        std::filesystem::temp_directory_path() /
        fmt::format(
            "bam_virtual_host_{}_{}.json",
            ::testing::UnitTest::GetInstance()->current_test_info()->name(),
            getpid());
  }

  void TearDown() override {
    bam_virtual_host::set_poller_ids(0, 0);
    std::filesystem::remove(_broker_config);
  }

  void write_broker_config(const std::string& ids) {
    std::ofstream f(_broker_config);
    f << R"({"centreonBroker": {"broker_id": 1, "broker_name": "test", )" << ids
      << R"(, "poller_name": "test"}})";
  }
};

TEST_F(bam_virtual_host_ids_test, other_name) {
  bam_virtual_host::set_poller_ids(1, 1001);
  auto from_poller_id = bam_virtual_host::other_name("_Module_BAM_1");
  ASSERT_TRUE(from_poller_id);
  ASSERT_EQ(from_poller_id->get(), "_Module_BAM_1001");
  auto from_uid = bam_virtual_host::other_name("_Module_BAM_1001");
  ASSERT_TRUE(from_uid);
  ASSERT_EQ(from_uid->get(), "_Module_BAM_1");
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_7"));
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_"));
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_1x"));
  ASSERT_FALSE(bam_virtual_host::other_name("host_1001"));
}

TEST_F(bam_virtual_host_ids_test, no_uid_no_fallback) {
  bam_virtual_host::set_poller_ids(1, 0);
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_1"));
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_0"));
}

TEST_F(bam_virtual_host_ids_test, no_poller_id_no_fallback) {
  bam_virtual_host::set_poller_ids(0, 1001);
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_1001"));
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_0"));
}

TEST_F(bam_virtual_host_ids_test, reset_removes_fallback) {
  bam_virtual_host::set_poller_ids(1, 1001);
  ASSERT_TRUE(bam_virtual_host::other_name("_Module_BAM_1"));
  bam_virtual_host::set_poller_ids(1, 0);
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_1"));
  ASSERT_FALSE(bam_virtual_host::other_name("_Module_BAM_1001"));
}

TEST_F(bam_virtual_host_ids_test, read_poller_ids_with_uid) {
  write_broker_config(R"("poller_id": 2, "uid": 123456789012345678)");
  std::pair<uint64_t, uint64_t> ids =
      cbmod::read_poller_ids(_broker_config.string());
  ASSERT_EQ(ids.first, 2u);
  ASSERT_EQ(ids.second, 123456789012345678u);
}

TEST_F(bam_virtual_host_ids_test, read_poller_ids_without_uid) {
  write_broker_config(R"("poller_id": 2)");
  std::pair<uint64_t, uint64_t> ids =
      cbmod::read_poller_ids(_broker_config.string());
  ASSERT_EQ(ids.first, 2u);
  ASSERT_EQ(ids.second, 0u);
}

TEST_F(bam_virtual_host_ids_test, read_poller_ids_invalid_file) {
  {
    std::ofstream f(_broker_config);
    f << "{ not json";
  }
  ASSERT_THROW(cbmod::read_poller_ids(_broker_config.string()), std::exception);
  ASSERT_THROW(cbmod::read_poller_ids(_broker_config.string() + ".missing"),
               std::exception);
}

TEST_F(bam_virtual_host_test, delete_service_downtime_by_uid_name) {
  create_bam_host("_Module_BAM_1");
  schedule_bam_downtime(true);
  ASSERT_EQ(
      downtimes::downtime_manager::instance().get_scheduled_downtimes().size(),
      1u);
  ASSERT_EQ(
      downtimes::downtime_manager::instance()
          .delete_downtime_by_hostname_service_description_start_time_comment(
              "_Module_BAM_1001", "ba_1", {false, 0}, ""),
      1);
  ASSERT_TRUE(downtimes::downtime_manager::instance()
                  .get_scheduled_downtimes()
                  .empty());
}

TEST_F(bam_virtual_host_test, delete_host_downtime_by_poller_id_name) {
  create_bam_host("_Module_BAM_1001");
  schedule_bam_downtime(false);
  ASSERT_EQ(
      downtimes::downtime_manager::instance()
          .delete_downtime_by_hostname_service_description_start_time_comment(
              "_Module_BAM_1", "", {false, 0}, ""),
      1);
  ASSERT_TRUE(downtimes::downtime_manager::instance()
                  .get_scheduled_downtimes()
                  .empty());
}

TEST_F(bam_virtual_host_test, delete_downtime_other_name_keeps_it) {
  create_bam_host("_Module_BAM_1");
  schedule_bam_downtime(true);
  ASSERT_EQ(
      downtimes::downtime_manager::instance()
          .delete_downtime_by_hostname_service_description_start_time_comment(
              "_Module_BAM_7", "ba_1", {false, 0}, ""),
      0);
  ASSERT_EQ(
      downtimes::downtime_manager::instance().get_scheduled_downtimes().size(),
      1u);
}

/* The downtimes of a BA virtual service are kept in retention.dat like the
 * others. BAM recognises its own inherited downtimes and reconciles them when
 * Engine restarts; a downtime set by a user on a BA must survive the restart.
 */
static std::string retention_of_scheduled_downtimes() {
  std::ostringstream os;
  for (auto& [start, dt] :
       downtimes::downtime_manager::instance().get_scheduled_downtimes())
    dt->retention(os);
  return os.str();
}

TEST_F(bam_virtual_host_test, retention_keeps_user_downtime_on_ba) {
  create_bam_host("_Module_BAM_1");
  time_t now = time(nullptr);
  uint64_t downtime_id;
  ASSERT_EQ(downtimes::downtime_manager::instance().schedule_downtime(
                downtimes::downtime::service_downtime, 12, 25, now, "admin",
                "maintenance of the BA", now, now + 3600, true, 0, 3600,
                &downtime_id),
            OK);
  std::string ret = retention_of_scheduled_downtimes();
  EXPECT_NE(ret.find("servicedowntime {"), std::string::npos)
      << "a downtime set by a user on a BA is not kept in retention";
  EXPECT_NE(ret.find("service_description=ba_1"), std::string::npos);
}

TEST_F(bam_virtual_host_test, retention_keeps_bam_inherited_downtime) {
  create_bam_host("_Module_BAM_1");
  time_t now = time(nullptr);
  uint64_t downtime_id;
  ASSERT_EQ(downtimes::downtime_manager::instance().schedule_downtime(
                downtimes::downtime::service_downtime, 12, 25, now,
                "Centreon Broker BAM Module",
                "Automatic downtime triggered by BA downtime inheritance", now,
                4102444799, true, 0, 0, &downtime_id),
            OK);
  std::string ret = retention_of_scheduled_downtimes();
  EXPECT_NE(ret.find("author=Centreon Broker BAM Module"), std::string::npos)
      << "the inherited downtime of a BA is not kept in retention: BAM "
         "reconciles it at Engine restart instead of setting a new one";
}
