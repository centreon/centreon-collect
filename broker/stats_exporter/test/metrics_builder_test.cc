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

#include "com/centreon/broker/stats_exporter/metrics_builder.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using ::opentelemetry::proto::common::v1::KeyValue;
using ::opentelemetry::proto::metrics::v1::Metric;
using ::opentelemetry::proto::metrics::v1::NumberDataPoint;

namespace {

constexpr time_t k_start = 1'000'000;
constexpr time_t k_now = k_start + 120;

/* Attributes of a datapoint or a resource as strings, ints printed. */
absl::flat_hash_map<std::string, std::string> attributes(
    const google::protobuf::RepeatedPtrField<KeyValue>& kvs) {
  absl::flat_hash_map<std::string, std::string> retval;
  for (const auto& kv : kvs)
    retval[kv.key()] = kv.value().has_int_value()
                           ? std::to_string(kv.value().int_value())
                           : kv.value().string_value();
  return retval;
}

class stats_exporter_metrics_builder_test : public ::testing::Test {
 protected:
  broker_snapshot snapshot;
  metrics_builder::ExportRequest request;
  uint64_t nb_points = 0;

  void SetUp() override {
    snapshot.identity = {"central-broker-master", 1, "Central", "26.10.0"};
    snapshot.start_time = k_start;
    snapshot.now = k_now;
    snapshot.pool_size = 4;
  }

  void build() { request = metrics_builder::build(snapshot, &nb_points); }

  const Metric* metric(const std::string& name) const {
    for (const auto& m : request.resource_metrics(0).scope_metrics(0).metrics())
      if (m.name() == name)
        return &m;
    return nullptr;
  }

  /* Datapoints of a metric, gauge or sum, whose attributes contain filter. */
  std::vector<const NumberDataPoint*> points(
      const std::string& name,
      const absl::flat_hash_map<std::string, std::string>& filter = {}) const {
    std::vector<const NumberDataPoint*> retval;
    const Metric* m = metric(name);
    if (!m)
      return retval;
    const auto& dps =
        m->has_gauge() ? m->gauge().data_points() : m->sum().data_points();
    for (const auto& p : dps) {
      auto attrs = attributes(p.attributes());
      bool match = true;
      for (const auto& [k, v] : filter)
        if (attrs[k] != v)
          match = false;
      if (match)
        retval.push_back(&p);
    }
    return retval;
  }

  int64_t int_value(
      const std::string& name,
      const absl::flat_hash_map<std::string, std::string>& filter = {}) {
    auto p = points(name, filter);
    EXPECT_EQ(p.size(), 1u) << name;
    return p.empty() ? -1 : p[0]->as_int();
  }
};

}  // namespace

TEST_F(stats_exporter_metrics_builder_test, resource_names_this_broker) {
  build();
  ASSERT_EQ(request.resource_metrics_size(), 1);
  auto attrs = attributes(request.resource_metrics(0).resource().attributes());
  EXPECT_EQ(attrs["service.name"], "centreon-broker");
  EXPECT_EQ(attrs["service.namespace"], "centreon");
  EXPECT_EQ(attrs["service.instance.id"], "central-broker-master");
  EXPECT_EQ(attrs["service.version"], "26.10.0");
  EXPECT_EQ(attrs["centreon.broker.poller.id"], "1");
  EXPECT_EQ(attrs["centreon.broker.poller.name"], "Central");
  EXPECT_EQ(request.resource_metrics(0).scope_metrics(0).scope().name(),
            "centreon.broker.stats_exporter");
}

TEST_F(stats_exporter_metrics_builder_test, uptime_and_thread_pool) {
  build();
  auto uptime = points("process.uptime");
  ASSERT_EQ(uptime.size(), 1u);
  EXPECT_DOUBLE_EQ(uptime[0]->as_double(), 120.0);
  EXPECT_EQ(uptime[0]->time_unix_nano(), k_now * 1000000000ull);
  EXPECT_EQ(metric("process.uptime")->unit(), "s");
  EXPECT_EQ(int_value("centreon.broker.thread_pool.size"), 4);
}

TEST_F(stats_exporter_metrics_builder_test, muxer_endpoint_is_an_attribute) {
  MuxerStats& m = (*snapshot.processing.mutable_muxers())["central-rrd"];
  m.set_total_events(12);
  m.set_unacknowledged_events(3);
  m.mutable_queue_file()->set_file_percent_processed(25.0);
  (*snapshot.processing.mutable_muxers())["central-sql"].set_total_events(1);
  build();

  const absl::flat_hash_map<std::string, std::string> rrd{
      {"centreon.broker.endpoint", "central-rrd"}};
  EXPECT_EQ(int_value("centreon.broker.muxer.queued_events", rrd), 12);
  EXPECT_EQ(int_value("centreon.broker.muxer.unacknowledged_events", rrd), 3);
  auto progress = points("centreon.broker.muxer.retention.progress", rrd);
  ASSERT_EQ(progress.size(), 1u);
  EXPECT_DOUBLE_EQ(progress[0]->as_double(), 0.25);
  EXPECT_EQ(points("centreon.broker.muxer.queued_events").size(), 2u)
      << "one metric, one datapoint per endpoint";
  EXPECT_TRUE(points("centreon.broker.muxer.retention.progress",
                     {{"centreon.broker.endpoint", "central-sql"}})
                  .empty())
      << "no retention file, no progress";
}

TEST_F(stats_exporter_metrics_builder_test, endpoint_health) {
  endpoint_view rrd_output;
  rrd_output.name = "central-rrd";
  rrd_output.connected = true;
  rrd_output.last_event = k_now - 5;
  rrd_output.event_rate = 12.5;
  endpoint_view map_output;
  map_output.name = "central-map";
  snapshot.endpoints = {rrd_output, map_output};
  build();

  const absl::flat_hash_map<std::string, std::string> rrd{
      {"centreon.broker.endpoint", "central-rrd"}};
  const absl::flat_hash_map<std::string, std::string> map{
      {"centreon.broker.endpoint", "central-map"}};
  EXPECT_EQ(int_value("centreon.broker.endpoint.connected", rrd), 1);
  EXPECT_EQ(int_value("centreon.broker.endpoint.connected", map), 0);
  EXPECT_EQ(int_value("centreon.broker.endpoint.last_event", rrd), k_now - 5);
  EXPECT_DOUBLE_EQ(
      points("centreon.broker.endpoint.event_rate", rrd)[0]->as_double(), 12.5);
  EXPECT_TRUE(points("centreon.broker.endpoint.last_event", map).empty())
      << "no event yet, no time";
}

TEST_F(stats_exporter_metrics_builder_test, connector_counts_its_events) {
  endpoint_view sql;
  sql.name = "central-sql";
  sql.events = {k_start + 10, 0, 500, 2};
  snapshot.endpoints = {sql};
  build();

  auto written = points(
      "centreon.broker.endpoint.events",
      {{"centreon.broker.endpoint", "central-sql"}, {"direction", "written"}});
  ASSERT_EQ(written.size(), 1u);
  EXPECT_EQ(written[0]->as_int(), 500);
  EXPECT_EQ(written[0]->start_time_unix_nano(), (k_start + 10) * 1000000000ull)
      << "counted since the creation of the endpoint";
  EXPECT_EQ(int_value("centreon.broker.endpoint.errors",
                      {{"centreon.broker.endpoint", "central-sql"}}),
            2);
  EXPECT_TRUE(metric("centreon.broker.endpoint.events")->sum().is_monotonic());
}

TEST_F(stats_exporter_metrics_builder_test, acceptor_counts_per_client) {
  endpoint_view input;
  input.name = "central-broker-master-input";
  input.acceptor = true;
  client_view poller;
  poller.name = "central-module-master2";
  poller.poller_id = 2;
  poller.poller_name = "poller-2";
  poller.connected = true;
  poller.events = {k_now - 60, 1200, 3, 0};
  client_view map;
  map.name = "central-broker-master-input-1";
  map.connected = true;
  map.events = {k_now - 30, 0, 800, 1};
  input.clients = {poller, map};
  snapshot.endpoints = {input};
  build();

  auto received =
      points("centreon.poller.events.received", {{"centreon.poller.id", "2"}});
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ(received[0]->as_int(), 1200);
  EXPECT_EQ(received[0]->start_time_unix_nano(), (k_now - 60) * 1000000000ull)
      << "counted since the connection";
  EXPECT_EQ(attributes(received[0]->attributes())["centreon.peer.name"],
            "central-module-master2");
  EXPECT_EQ(points("centreon.poller.events.received").size(), 1u)
      << "a client without poller is no poller";
  EXPECT_EQ(int_value("centreon.broker.endpoint.events",
                      {{"centreon.peer.name", "central-broker-master-input-1"},
                       {"direction", "written"}}),
            800);
  EXPECT_EQ(
      int_value("centreon.broker.endpoint.errors",
                {{"centreon.peer.name", "central-broker-master-input-1"}}),
      1);
}

TEST_F(stats_exporter_metrics_builder_test, rrd_and_lua_outputs) {
  endpoint_view rrd;
  rrd.name = "central-rrd";
  rrd.stream_since = k_now - 50;
  rrd.rrd_updates = 4000;
  rrd.rrd_rebuilds_pending = 2;
  endpoint_view lua;
  lua.name = "notifications";
  lua.stream_since = k_now - 40;
  lua.lua_events = 90;
  lua.lua_errors = 4;
  snapshot.endpoints = {rrd, lua};
  build();

  auto updates = points("centreon.broker.rrd.updates");
  ASSERT_EQ(updates.size(), 1u);
  EXPECT_EQ(updates[0]->as_int(), 4000);
  EXPECT_EQ(updates[0]->start_time_unix_nano(), (k_now - 50) * 1000000000ull)
      << "counted since the stream was opened";
  EXPECT_EQ(int_value("centreon.broker.rrd.rebuilds.pending"), 2);
  EXPECT_EQ(int_value("centreon.broker.lua.events",
                      {{"centreon.broker.endpoint", "notifications"}}),
            90);
  EXPECT_EQ(int_value("centreon.broker.lua.errors"), 4);
  EXPECT_TRUE(points("centreon.broker.lua.events",
                     {{"centreon.broker.endpoint", "central-rrd"}})
                  .empty())
      << "not a Lua output";
}

TEST_F(stats_exporter_metrics_builder_test, sql_errors_by_type) {
  auto* c = snapshot.sql.add_connections();
  (*c->mutable_errors())["deadlock"] = 3;
  (*c->mutable_errors())["connection_lost"] = 1;
  build();

  EXPECT_EQ(int_value("centreon.broker.sql.errors",
                      {{"centreon.sql.connection.id", "0"},
                       {"error.type", "deadlock"}}),
            3);
  EXPECT_EQ(int_value("centreon.broker.sql.errors",
                      {{"error.type", "connection_lost"}}),
            1);
}

TEST_F(stats_exporter_metrics_builder_test, sql_connection_has_its_own_start) {
  /* The connection 0 was removed: 3 is now the first of the list. */
  for (uint32_t id : {3u, 1u}) {
    auto* c = snapshot.sql.add_connections();
    c->set_id(id);
    c->set_created_at(k_start + 10 * id);
    c->mutable_statement_durations()->set_count(id);
    (*c->mutable_errors())["other"] = id;
  }
  build();

  const Metric* duration = metric("centreon.broker.sql.query.duration");
  ASSERT_NE(duration, nullptr);
  ASSERT_EQ(duration->histogram().data_points_size(), 2);
  for (const auto& h : duration->histogram().data_points()) {
    EXPECT_EQ(attributes(h.attributes())["centreon.sql.connection.id"],
              std::to_string(h.count()));
    EXPECT_EQ(h.start_time_unix_nano(),
              (k_start + 10 * h.count()) * 1000000000ull);
  }
  for (uint32_t id : {3u, 1u}) {
    auto errors = points("centreon.broker.sql.errors",
                         {{"centreon.sql.connection.id", std::to_string(id)}});
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors[0]->as_int(), id);
    EXPECT_EQ(errors[0]->start_time_unix_nano(),
              (k_start + 10 * id) * 1000000000ull);
  }
}

TEST_F(stats_exporter_metrics_builder_test, sql_connection_is_an_attribute) {
  auto* c = snapshot.sql.add_connections();
  c->set_waiting_tasks(5);
  c->set_activity_percent(50);
  auto* q = c->mutable_query_durations();
  for (double b : {0.1, 1.0})
    q->add_explicit_bounds(b);
  for (uint64_t n : {5u, 2u, 1u})
    q->add_bucket_counts(n);
  q->set_count(8);
  q->set_sum(4.5);
  snapshot.sql.add_connections()->set_id(1);
  build();

  const absl::flat_hash_map<std::string, std::string> first{
      {"centreon.sql.connection.id", "0"}};
  EXPECT_EQ(int_value("centreon.broker.sql.connection.waiting_tasks", first),
            5);
  EXPECT_DOUBLE_EQ(
      points("centreon.broker.sql.connection.activity", first)[0]->as_double(),
      0.5);
  const Metric* duration = metric("centreon.broker.sql.query.duration");
  ASSERT_NE(duration, nullptr);
  ASSERT_TRUE(duration->has_histogram());
  ASSERT_EQ(duration->histogram().data_points_size(), 1)
      << "no statement run, no statement histogram";
  const auto& h = duration->histogram().data_points(0);
  auto attrs = attributes(h.attributes());
  EXPECT_EQ(attrs["kind"], "query");
  EXPECT_EQ(attrs["centreon.sql.connection.id"], "0");
  EXPECT_EQ(h.count(), 8u);
  EXPECT_DOUBLE_EQ(h.sum(), 4.5);
  ASSERT_EQ(h.bucket_counts_size(), 3);
  EXPECT_EQ(h.bucket_counts(2), 1u);
  EXPECT_EQ(h.explicit_bounds_size(), 2);
  EXPECT_EQ(points("centreon.broker.sql.connection.waiting_tasks").size(), 2u);
}

TEST_F(stats_exporter_metrics_builder_test, pollers_and_their_summary) {
  poller_record ok;
  ok.id = 2;
  ok.name = "poller-2";
  ok.version = "26.10.0";
  ok.last_heartbeat = k_now - 20;
  ok.health = poller_health::ok;
  poller_record down;
  down.id = 3;
  down.name = "poller-3";
  down.health = poller_health::disconnected;
  snapshot.pollers.pollers = {ok, down};

  peer_record peer;
  peer.poller_id = 3;
  peer.poller_name = "poller-3";
  peer.broker_name = "module3";
  peer.type = "engine";
  peer.connected = false;
  peer.abnormal = 2;
  peer.graceful = 1;
  snapshot.pollers.peers = {peer};
  build();

  const absl::flat_hash_map<std::string, std::string> p2{
      {"centreon.poller.id", "2"}};
  EXPECT_EQ(int_value("centreon.poller.heartbeat.last_received", p2),
            k_now - 20);
  EXPECT_EQ(int_value("centreon.poller.running", p2), 1);
  auto info = points("centreon.poller.info", p2);
  ASSERT_EQ(info.size(), 1u);
  EXPECT_EQ(attributes(info[0]->attributes())["centreon.engine.version"],
            "26.10.0");
  EXPECT_TRUE(points("centreon.poller.heartbeat.last_received",
                     {{"centreon.poller.id", "3"}})
                  .empty())
      << "no heartbeat received, no timestamp";
  EXPECT_TRUE(
      points("centreon.poller.info", {{"centreon.poller.id", "3"}}).empty())
      << "version unknown, no info";

  const absl::flat_hash_map<std::string, std::string> p3{
      {"centreon.poller.id", "3"},
      {"centreon.peer.name", "module3"},
      {"centreon.peer.type", "engine"}};
  EXPECT_EQ(int_value("centreon.poller.connected", p3), 0);
  EXPECT_TRUE(points("centreon.poller.connected_since").empty());
  auto abnormal = points("centreon.poller.disconnections",
                         {{"centreon.poller.id", "3"}, {"reason", "abnormal"}});
  ASSERT_EQ(abnormal.size(), 1u);
  EXPECT_EQ(abnormal[0]->as_int(), 2);
  EXPECT_EQ(abnormal[0]->start_time_unix_nano(), k_start * 1000000000ull);
  const Metric* disconnections = metric("centreon.poller.disconnections");
  ASSERT_TRUE(disconnections->has_sum());
  EXPECT_TRUE(disconnections->sum().is_monotonic());
  EXPECT_EQ(int_value("centreon.poller.disconnections",
                      {{"centreon.poller.id", "3"}, {"reason", "graceful"}}),
            1);

  EXPECT_EQ(int_value("centreon.pollers", {{"state", "ok"}}), 1);
  EXPECT_EQ(int_value("centreon.pollers", {{"state", "disconnected"}}), 1);
  EXPECT_EQ(int_value("centreon.pollers", {{"state", "stale"}}), 0)
      << "every state is exported, so that a 0 is visible";
  EXPECT_EQ(int_value("centreon.pollers", {{"state", "stopped"}}), 0);
}

TEST_F(stats_exporter_metrics_builder_test, export_failures_by_status_code) {
  build();
  EXPECT_EQ(metric("centreon.broker.stats_exporter.export.failures"), nullptr)
      << "no failure, no metric";
  snapshot.export_failures[14] = 3;
  build();
  EXPECT_EQ(int_value("centreon.broker.stats_exporter.export.failures",
                      {{"rpc.grpc.status_code", "14"}}),
            3);
}

TEST_F(stats_exporter_metrics_builder_test, counts_the_datapoints) {
  build();
  /* process.uptime, thread_pool.size and the four centreon.pollers states */
  EXPECT_EQ(nb_points, 6u);
}
