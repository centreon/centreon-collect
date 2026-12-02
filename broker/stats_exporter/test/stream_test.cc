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

#include "com/centreon/broker/stats_exporter/stream.hh"

#include <gtest/gtest.h>

#include "com/centreon/broker/exceptions/shutdown.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace {

/* Records exports instead of performing them; lets the test decide when (and
 * how) each one completes. */
class fake_exporter : public otlp::exporter_base {
 public:
  struct call {
    ExportRequest request;
    export_callback cb;
  };
  std::vector<call> calls;
  bool auto_complete = true;

  void export_async(ExportRequest&& request,
                    uint64_t nb_data,
                    export_callback cb) override {
    calls.push_back({std::move(request), cb});
    if (auto_complete)
      cb(::grpc::Status::OK, ExportResponse{}, nb_data);
  }
};

class fake_source : public broker_source {
 public:
  void stats(ProcessingStats* processing, SqlManagerStats*) const override {
    (*processing->mutable_muxers())["central-sql"].set_total_events(7);
  }
  size_t pool_size() const override { return 3; }
  broker_identity identity() const override {
    return {"central-broker-master", 1, "Central", "26.10.0"};
  }
};

class stats_exporter_stream_test : public ::testing::Test {
 protected:
  std::shared_ptr<fake_exporter> exporter;
  std::shared_ptr<fake_source> source;
  std::shared_ptr<asio::io_context> io_context;
  std::shared_ptr<stream> s;

  void SetUp() override {
    exporter = std::make_shared<fake_exporter>();
    source = std::make_shared<fake_source>();
    auto logger = log_v2::instance().get(log_v2::STATS);
    io_context = std::make_shared<asio::io_context>();
    s = std::make_shared<stream>(std::make_shared<exporter_config>(), source,
                                 exporter, io_context, logger,
                                 std::time(nullptr));
  }

  void TearDown() override { s->stop(); }

  /* Value of the datapoint of a metric whose attribute key equals value, or
   * the first datapoint if key is empty; -1 if absent. */
  static int64_t value(const otlp::exporter_base::ExportRequest& r,
                       const std::string& name,
                       const std::string& key = "",
                       const std::string& attr_value = "") {
    for (const auto& m : r.resource_metrics(0).scope_metrics(0).metrics()) {
      if (m.name() != name)
        continue;
      const auto& dps =
          m.has_gauge() ? m.gauge().data_points() : m.sum().data_points();
      for (const auto& p : dps) {
        if (key.empty())
          return p.as_int();
        for (const auto& a : p.attributes())
          if (a.key() == key && a.value().string_value() == attr_value)
            return p.as_int();
      }
    }
    return -1;
  }
};

}  // namespace

TEST_F(stats_exporter_stream_test, source_feeds_the_export) {
  ASSERT_TRUE(s->export_now());
  ASSERT_EQ(exporter->calls.size(), 1u);
  const auto& r = exporter->calls[0].request;
  EXPECT_EQ(value(r, "centreon.broker.muxer.queued_events"), 7);
  EXPECT_EQ(value(r, "centreon.broker.thread_pool.size"), 3);
}

TEST_F(stats_exporter_stream_test, one_export_in_flight) {
  exporter->auto_complete = false;
  ASSERT_TRUE(s->export_now());
  EXPECT_FALSE(s->export_now()) << "the previous export is not finished";
  EXPECT_EQ(exporter->calls.size(), 1u);

  exporter->calls[0].cb(::grpc::Status(::grpc::StatusCode::UNAVAILABLE, "down"),
                        {}, 0);
  ASSERT_TRUE(s->export_now());
  EXPECT_EQ(value(exporter->calls[1].request,
                  "centreon.broker.stats_exporter.export.failures"),
            1)
      << "the failed export is counted in the next one";

  nlohmann::json tree;
  s->statistics(tree);
  EXPECT_EQ(tree["exports_skipped"], 1);
  EXPECT_EQ(tree["export_failures"], 1);
}

TEST_F(stats_exporter_stream_test, stopped_stream_exports_nothing) {
  EXPECT_EQ(s->stop(), 0);
  EXPECT_FALSE(s->export_now());
  EXPECT_TRUE(exporter->calls.empty());
}

TEST_F(stats_exporter_stream_test, stream_is_write_only) {
  std::shared_ptr<io::data> d;
  EXPECT_THROW(s->read(d, 0), exceptions::shutdown);
}

TEST_F(stats_exporter_stream_test, timer_exports_every_interval) {
  auto conf = std::make_shared<exporter_config>();
  conf->export_interval = 1;
  auto timed = std::make_shared<stream>(conf, source, exporter, io_context,
                                        log_v2::instance().get(log_v2::STATS),
                                        std::time(nullptr));
  timed->start();
  /* Bounded by the deadline: the run stops at the first export. */
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (exporter->calls.empty() && std::chrono::steady_clock::now() < deadline)
    io_context->run_one_for(std::chrono::milliseconds(100));
  EXPECT_EQ(exporter->calls.size(), 1u);
  timed->stop();
  io_context->run_for(std::chrono::milliseconds(100));
}
