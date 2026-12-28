/**
 * Copyright 2014, 2022-2024 Centreon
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

#include "com/centreon/broker/bam/monitoring_stream.hh"

#include <gtest/gtest.h>
#include <fstream>

#include "bbdo/bam/ba_status.hh"
#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/multiplexing/engine.hh"
#include "com/centreon/broker/neb/acknowledgement.hh"
#include "com/centreon/broker/persistent_cache.hh"
#include "common/log_v2/log_v2.hh"

using log_v2 = com::centreon::common::log_v2::log_v2;
using namespace com::centreon::broker;
using namespace com::centreon::broker::bam;

const std::string db_user = "root";
const std::string db_password = "centreon";

class BamMonitoringStream : public testing::Test {
  void SetUp() override {
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
  }
  void TearDown() override { config::applier::deinit(); }
};

TEST_F(BamMonitoringStream, WriteKpi) {
  database_config cfg("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                      "centreon");
  database_config storage("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                          "centreon_storage");

  std::shared_ptr<persistent_cache> cache;
  std::unique_ptr<monitoring_stream> ms;

  ASSERT_NO_THROW(ms.reset(new monitoring_stream(
      "", cfg, storage, cache, log_v2::instance().get(log_v2::BAM))));
  /* As the failover does once it opened the stream. */
  ASSERT_NO_THROW(ms->update());

  std::shared_ptr<pb_kpi_status> st{std::make_shared<pb_kpi_status>()};
  st->mut_obj().set_kpi_id(1);

  ms->write(std::static_pointer_cast<io::data>(st));
}

TEST_F(BamMonitoringStream, WriteBA) {
  database_config cfg("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                      "centreon");
  database_config storage("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                          "centreon_storage");
  ;
  std::shared_ptr<persistent_cache> cache;
  std::unique_ptr<monitoring_stream> ms;

  ASSERT_NO_THROW(ms.reset(new monitoring_stream(
      "", cfg, storage, cache, log_v2::instance().get(log_v2::BAM))));
  /* As the failover does once it opened the stream. */
  ASSERT_NO_THROW(ms->update());

  std::shared_ptr<ba_status> st{std::make_shared<ba_status>(ba_status())};

  ms->write(std::static_pointer_cast<io::data>(st));
}

TEST_F(BamMonitoringStream, WorkWithNoPendigMysqlRequest) {
  database_config cfg("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                      "centreon", 0);
  database_config storage("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                          "centreon_storage", 0);
  ;
  std::shared_ptr<persistent_cache> cache;
  std::unique_ptr<monitoring_stream> ms;

  ASSERT_NO_THROW(ms.reset(new monitoring_stream(
      "", cfg, storage, cache, log_v2::instance().get(log_v2::BAM))));
  /* As the failover does once it opened the stream. */
  ASSERT_NO_THROW(ms->update());

  std::shared_ptr<ba_status> st{std::make_shared<ba_status>(ba_status())};

  ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(st)), 1);

  std::shared_ptr<neb::acknowledgement> dt{
      std::make_shared<neb::acknowledgement>()};

  ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(dt)), 1);
}

TEST_F(BamMonitoringStream, WorkWithPendigMysqlRequest) {
  database_config cfg("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                      "centreon", 5);
  database_config storage("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                          "centreon_storage", 5);
  ;
  std::shared_ptr<persistent_cache> cache;
  std::unique_ptr<monitoring_stream> ms;

  ASSERT_NO_THROW(ms.reset(new monitoring_stream(
      "", cfg, storage, cache, log_v2::instance().get(log_v2::BAM))));
  /* As the failover does once it opened the stream. */
  ASSERT_NO_THROW(ms->update());

  std::shared_ptr<ba_status> st{std::make_shared<ba_status>(ba_status())};

  for (unsigned ii = 0; ii < 4; ++ii) {
    ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(st)), 0);
  }
  ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(st)), 5);

  std::shared_ptr<neb::acknowledgement> dt{
      std::make_shared<neb::acknowledgement>()};

  ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(st)), 0);
  for (unsigned ii = 0; ii < 48; ++ii) {
    std::cout << ii << std::endl;
    ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(dt)), 0);
  }
  ASSERT_EQ(ms->write(std::static_pointer_cast<io::data>(dt)), 50);
}

/* A stream destroyed before its first update() succeeded (configuration
 * error, stop of cbd during the opening) has not read the cache: it must not
 * replace it by its empty state. */
TEST_F(BamMonitoringStream, NoFirstUpdateKeepsTheCache) {
  database_config cfg("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                      "centreon");
  database_config storage("MySQL", "127.0.0.1", "", 3306, db_user, db_password,
                          "centreon_storage");
  const std::string cache_file("/tmp/bam_monitoring_stream_test_cache");
  const std::string content("the cache of the previous stream");
  {
    std::ofstream ofs(cache_file, std::ios::binary | std::ios::trunc);
    ofs << content;
  }
  auto cache = std::make_shared<persistent_cache>(
      cache_file, log_v2::instance().get(log_v2::BAM));
  std::unique_ptr<monitoring_stream> ms;
  ASSERT_NO_THROW(ms.reset(new monitoring_stream(
      "", cfg, storage, cache, log_v2::instance().get(log_v2::BAM))));
  /* No update(): the stream is destroyed right after its opening. */
  ms.reset();
  cache.reset();

  std::ifstream ifs(cache_file, std::ios::binary);
  std::string after((std::istreambuf_iterator<char>(ifs)),
                    std::istreambuf_iterator<char>());
  EXPECT_EQ(after, content) << "the cache was written by a stream that did "
                               "not read it";
  ::remove(cache_file.c_str());
}
