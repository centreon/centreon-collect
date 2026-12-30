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
#include "com/centreon/broker/neb/internal.hh"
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
  /* Throw before taking the request, as an allocation failure would. */
  bool throw_on_export = false;
  /* false: cancel_exports() leaves the calls pending, as a call that gRPC
   * completes only at its deadline. */
  bool cancel_completes = true;
  bool cancelled = false;

  void export_async(ExportRequest&& request,
                    uint64_t nb_data,
                    export_callback&& cb) override {
    if (throw_on_export)
      throw std::bad_alloc();
    /* Each callback runs once, whether the test or cancel_exports() ends the
     * call first. */
    auto done = std::make_shared<std::atomic_bool>(false);
    export_callback once = [done, cb = std::move(cb)](
                               const ::grpc::Status& status,
                               const ExportResponse& response, uint64_t n) {
      if (!done->exchange(true))
        cb(status, response, n);
    };
    calls.push_back({std::move(request), once});
    if (auto_complete)
      once(::grpc::Status::OK, ExportResponse{}, nb_data);
  }

  void cancel_exports() override {
    cancelled = true;
    if (cancel_completes)
      for (auto& c : calls)
        c.cb(::grpc::Status(::grpc::StatusCode::CANCELLED, "cancelled"), {}, 0);
  }
};

class fake_source : public broker_source {
 public:
  std::vector<peer_view> connected;
  std::vector<client_view> clients;

  std::vector<peer_view> peers() const override { return connected; }
  void stats(ProcessingStats* processing, SqlManagerStats*) const override {
    (*processing->mutable_muxers())["central-sql"].set_total_events(7);
  }
  std::vector<endpoint_view> endpoints() const override {
    endpoint_view rrd;
    rrd.name = "central-rrd";
    rrd.connected = true;
    rrd.last_event = 1700000000;
    endpoint_view input;
    input.name = "central-broker-master-input";
    input.acceptor = true;
    input.clients = clients;
    return {rrd, input};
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
  poller_registry::pointer registry;
  std::shared_ptr<asio::io_context> io_context;
  std::shared_ptr<stream> s;

  void SetUp() override {
    exporter = std::make_shared<fake_exporter>();
    source = std::make_shared<fake_source>();
    auto logger = log_v2::instance().get(log_v2::STATS);
    const time_t now = std::time(nullptr);
    registry = std::make_shared<poller_registry>(now, nullptr, logger);
    io_context = std::make_shared<asio::io_context>();
    s = std::make_shared<stream>(std::make_shared<exporter_config>(), registry,
                                 source, exporter, io_context, logger, now);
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

TEST_F(stats_exporter_stream_test, instance_events_feed_the_export) {
  auto instance = std::make_shared<neb::pb_instance>();
  instance->mut_obj().set_instance_id(2);
  instance->mut_obj().set_name("poller-2");
  instance->mut_obj().set_running(true);
  instance->mut_obj().set_version("26.10.0");
  EXPECT_EQ(s->write(instance), 1) << "acknowledged at once";

  auto status = std::make_shared<neb::pb_instance_status>();
  status->mut_obj().set_instance_id(2);
  EXPECT_EQ(s->write(status), 1);

  ASSERT_TRUE(s->export_now());
  ASSERT_EQ(exporter->calls.size(), 1u);
  const auto& r = exporter->calls[0].request;
  EXPECT_EQ(value(r, "centreon.pollers", "state", "ok"), 1);
  EXPECT_GT(value(r, "centreon.poller.heartbeat.last_received"), 0);
  EXPECT_EQ(value(r, "centreon.broker.muxer.queued_events"), 7);
  EXPECT_EQ(value(r, "centreon.broker.thread_pool.size"), 3);
  EXPECT_EQ(value(r, "centreon.broker.endpoint.connected",
                  "centreon.broker.endpoint", "central-rrd"),
            1);
  EXPECT_EQ(value(r, "centreon.broker.endpoint.last_event",
                  "centreon.broker.endpoint", "central-rrd"),
            1700000000);
}

TEST_F(stats_exporter_stream_test, peers_are_read_at_each_export) {
  source->connected = {{2, "poller-2", "module2", "engine", 100}};
  ASSERT_TRUE(s->export_now());
  EXPECT_EQ(value(exporter->calls[0].request, "centreon.poller.connected",
                  "centreon.peer.name", "module2"),
            1);

  source->connected.clear();
  ASSERT_TRUE(s->export_now());
  const auto& r = exporter->calls[1].request;
  EXPECT_EQ(
      value(r, "centreon.poller.connected", "centreon.peer.name", "module2"),
      0);
  EXPECT_EQ(value(r, "centreon.pollers", "state", "disconnected"), 1);
  EXPECT_EQ(value(r, "centreon.poller.disconnections", "reason", "abnormal"),
            1);
}

TEST_F(stats_exporter_stream_test, broker_of_the_same_server_is_no_poller) {
  /* central-rrd connected to the central Broker: same poller id. */
  source->connected = {{1, "Central", "central-rrd", "broker", 100},
                       {2, "poller-2", "remote-2", "broker", 100}};
  ASSERT_TRUE(s->export_now());
  const auto& r = exporter->calls[0].request;
  EXPECT_EQ(value(r, "centreon.poller.connected", "centreon.peer.name",
                  "central-rrd"),
            -1);
  EXPECT_EQ(
      value(r, "centreon.poller.connected", "centreon.peer.name", "remote-2"),
      1)
      << "a remote server is a poller";
  EXPECT_EQ(registry->size(), 1u);
}

TEST_F(stats_exporter_stream_test, events_of_a_broker_of_the_same_server) {
  client_view rrd;
  rrd.name = "central-rrd";
  rrd.poller_id = 1;
  rrd.type = "broker";
  client_view poller;
  poller.name = "module2";
  poller.poller_id = 2;
  poller.type = "engine";
  source->clients = {rrd, poller};
  ASSERT_TRUE(s->export_now());
  const auto& r = exporter->calls[0].request;
  EXPECT_EQ(value(r, "centreon.poller.events.received", "centreon.peer.name",
                  "central-rrd"),
            -1)
      << "not a poller";
  EXPECT_EQ(value(r, "centreon.poller.events.received", "centreon.peer.name",
                  "module2"),
            0);
  EXPECT_EQ(value(r, "centreon.broker.endpoint.errors", "centreon.peer.name",
                  "central-rrd"),
            0)
      << "still a client of the input";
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

TEST_F(stats_exporter_stream_test, exporter_exception_allows_next_export) {
  exporter->throw_on_export = true;
  EXPECT_THROW(s->export_now(), std::bad_alloc);
  EXPECT_TRUE(exporter->calls.empty());

  exporter->throw_on_export = false;
  EXPECT_TRUE(s->export_now()) << "the failed export is not left in flight";
  EXPECT_EQ(exporter->calls.size(), 1u);

  nlohmann::json tree;
  s->statistics(tree);
  EXPECT_EQ(tree["exports_skipped"], 0);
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
  auto timed = std::make_shared<stream>(
      conf, registry, source, exporter, io_context,
      log_v2::instance().get(log_v2::STATS), std::time(nullptr));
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

namespace {
/* Throws once something that is not a std::exception. */
class throwing_source : public fake_source {
  mutable bool _thrown = false;

 public:
  size_t pool_size() const override {
    if (!_thrown) {
      _thrown = true;
      throw 42;
    }
    return 3;
  }
};
}  // namespace

TEST_F(stats_exporter_stream_test, unknown_exception_keeps_the_timer) {
  auto conf = std::make_shared<exporter_config>();
  conf->export_interval = 1;
  auto timed = std::make_shared<stream>(
      conf, registry, std::make_shared<throwing_source>(), exporter, io_context,
      log_v2::instance().get(log_v2::STATS), std::time(nullptr));
  timed->start();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  EXPECT_NO_THROW({
    while (exporter->calls.empty() &&
           std::chrono::steady_clock::now() < deadline)
      io_context->run_one_for(std::chrono::milliseconds(100));
  });
  EXPECT_EQ(exporter->calls.size(), 1u) << "the tick after the failure exports";
  timed->stop();
  io_context->run_for(std::chrono::milliseconds(100));
}

TEST_F(stats_exporter_stream_test, stop_waits_for_the_export_in_flight) {
  exporter->auto_complete = false;
  exporter->cancel_completes = false;
  ASSERT_TRUE(s->export_now());
  std::atomic_bool completed = false;
  /* The gRPC thread completes the call after stop() has started. */
  std::thread grpc_thread([this, &completed] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    completed = true;
    exporter->calls[0].cb(::grpc::Status::OK, {}, 0);
  });
  s->stop();
  EXPECT_TRUE(completed) << "stop() returned before the export completed";
  grpc_thread.join();
}

TEST_F(stats_exporter_stream_test, stop_cancels_the_export_in_flight) {
  auto conf = std::make_shared<exporter_config>();
  conf->export_timeout = 60;
  auto slow = std::make_shared<stream>(
      conf, registry, source, exporter, io_context,
      log_v2::instance().get(log_v2::STATS), std::time(nullptr));
  exporter->auto_complete = false;
  ASSERT_TRUE(slow->export_now());
  const auto start = std::chrono::steady_clock::now();
  slow->stop();
  EXPECT_TRUE(exporter->cancelled);
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(10))
      << "the cancelled call is not awaited until its deadline";
  nlohmann::json tree;
  slow->statistics(tree);
  EXPECT_EQ(tree["export_inflight"], false);
}

TEST_F(stats_exporter_stream_test, stop_is_bounded_by_export_timeout) {
  auto conf = std::make_shared<exporter_config>();
  conf->export_timeout = 1;
  auto stuck = std::make_shared<stream>(
      conf, registry, source, exporter, io_context,
      log_v2::instance().get(log_v2::STATS), std::time(nullptr));
  exporter->auto_complete = false;
  exporter->cancel_completes = false;
  ASSERT_TRUE(stuck->export_now());
  const auto start = std::chrono::steady_clock::now();
  stuck->stop();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5))
      << "a call that never completes does not block stop()";
  exporter->calls[0].cb(::grpc::Status::OK, {}, 0);
}

namespace {
/* Blocks the export tick in peers() until the test releases it. */
class blocking_source : public fake_source {
  mutable std::mutex _m;
  mutable std::condition_variable _cv;
  mutable bool _entered = false;
  bool _released = false;

 public:
  std::vector<peer_view> peers() const override {
    std::unique_lock<std::mutex> l(_m);
    _entered = true;
    _cv.notify_all();
    _cv.wait_for(l, std::chrono::seconds(10), [this] { return _released; });
    return {};
  }
  bool wait_entered() {
    std::unique_lock<std::mutex> l(_m);
    return _cv.wait_for(l, std::chrono::seconds(10),
                        [this] { return _entered; });
  }
  void release() {
    std::lock_guard<std::mutex> l(_m);
    _released = true;
    _cv.notify_all();
  }
};
}  // namespace

TEST_F(stats_exporter_stream_test, stop_waits_for_a_running_tick) {
  auto conf = std::make_shared<exporter_config>();
  conf->export_interval = 1;
  auto blocking = std::make_shared<blocking_source>();
  auto timed = std::make_shared<stream>(
      conf, registry, blocking, exporter, io_context,
      log_v2::instance().get(log_v2::STATS), std::time(nullptr));
  timed->start();
  std::thread pool_thread(
      [this] { io_context->run_for(std::chrono::seconds(15)); });
  ASSERT_TRUE(blocking->wait_entered());

  /* The tick has passed the _stopped test and gathers the snapshot when
   * stop() is called. */
  std::thread release_thread([&blocking] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    blocking->release();
  });
  timed->stop();
  EXPECT_EQ(exporter->calls.size(), 1u)
      << "stop() returned before the running tick ended";
  release_thread.join();
  io_context->stop();
  pool_thread.join();
}
