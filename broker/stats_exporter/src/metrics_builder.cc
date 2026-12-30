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

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using ::opentelemetry::proto::common::v1::KeyValue;
using ::opentelemetry::proto::metrics::v1::AGGREGATION_TEMPORALITY_CUMULATIVE;
using ::opentelemetry::proto::metrics::v1::HistogramDataPoint;
using ::opentelemetry::proto::metrics::v1::Metric;
using ::opentelemetry::proto::metrics::v1::NumberDataPoint;
using ::opentelemetry::proto::metrics::v1::ScopeMetrics;

namespace {

constexpr uint64_t k_ns = 1000000000ull;

void set_attribute(KeyValue* kv, std::string_view key, std::string_view value) {
  kv->set_key(std::string(key));
  kv->mutable_value()->set_string_value(std::string(value));
}

void set_attribute(KeyValue* kv, std::string_view key, int64_t value) {
  kv->set_key(std::string(key));
  kv->mutable_value()->set_int_value(value);
}

/**
 * @brief Adds metrics to a scope, one Metric per name, and counts the
 * datapoints.
 */
class scope_writer {
  ScopeMetrics* _scope;
  const uint64_t _now_ns;
  const uint64_t _start_ns;
  absl::flat_hash_map<std::string_view, Metric*> _metrics;
  uint64_t _points = 0;

  Metric* _metric(std::string_view name,
                  std::string_view description,
                  std::string_view unit) {
    Metric*& m = _metrics[name];
    if (!m) {
      m = _scope->add_metrics();
      m->set_name(std::string(name));
      m->set_description(std::string(description));
      m->set_unit(std::string(unit));
    }
    return m;
  }

 public:
  scope_writer(ScopeMetrics* scope, time_t now, time_t start)
      : _scope(scope), _now_ns(now * k_ns), _start_ns(start * k_ns) {}

  /**
   * @brief A new datapoint of a gauge.
   */
  NumberDataPoint* gauge(std::string_view name,
                         std::string_view description,
                         std::string_view unit) {
    NumberDataPoint* p =
        _metric(name, description, unit)->mutable_gauge()->add_data_points();
    p->set_time_unix_nano(_now_ns);
    ++_points;
    return p;
  }

  /**
   * @brief A new datapoint of a monotonic cumulative sum counted since since,
   * or since the start of Broker when since is 0.
   */
  NumberDataPoint* counter(std::string_view name,
                           std::string_view description,
                           std::string_view unit,
                           time_t since = 0) {
    auto* sum = _metric(name, description, unit)->mutable_sum();
    sum->set_aggregation_temporality(AGGREGATION_TEMPORALITY_CUMULATIVE);
    sum->set_is_monotonic(true);
    NumberDataPoint* p = sum->add_data_points();
    p->set_start_time_unix_nano(since ? since * k_ns : _start_ns);
    p->set_time_unix_nano(_now_ns);
    ++_points;
    return p;
  }

  /**
   * @brief A new datapoint of a cumulative histogram counted since the start
   * of Broker.
   */
  HistogramDataPoint* histogram(std::string_view name,
                                std::string_view description,
                                std::string_view unit) {
    auto* h = _metric(name, description, unit)->mutable_histogram();
    h->set_aggregation_temporality(AGGREGATION_TEMPORALITY_CUMULATIVE);
    HistogramDataPoint* p = h->add_data_points();
    p->set_start_time_unix_nano(_start_ns);
    p->set_time_unix_nano(_now_ns);
    ++_points;
    return p;
  }

  uint64_t points() const { return _points; }
};

/**
 * @brief Name the monitored poller of a datapoint: centreon.poller.id, and
 * centreon.poller.name when it is known.
 */
template <typename DataPoint>
void set_poller_attributes(DataPoint* p,
                           uint64_t poller_id,
                           const std::string& poller_name) {
  set_attribute(p->add_attributes(), "centreon.poller.id",
                static_cast<int64_t>(poller_id));
  if (!poller_name.empty())
    set_attribute(p->add_attributes(), "centreon.poller.name", poller_name);
}

/**
 * @brief Name the BBDO peer of a datapoint: its poller, its Broker name and its
 * type. A poller can have several peers, so the poller alone would give the
 * same attributes to several datapoints.
 */
void set_peer_attributes(NumberDataPoint* p, const peer_record& peer) {
  set_poller_attributes(p, peer.poller_id, peer.poller_name);
  set_attribute(p->add_attributes(), "centreon.peer.name", peer.broker_name);
  set_attribute(p->add_attributes(), "centreon.peer.type", peer.type);
}

/**
 * @brief Metrics of the monitored pollers, from the snapshot of the poller
 * registry: the connection of each BBDO peer, the state of each poller, then
 * the number of pollers per health.
 */
void add_poller_metrics(scope_writer& w, const broker_snapshot& s) {
  /* Per peer. A peer that is gone is still exported, with connected = 0: a
   * series that stops would not raise an alert. */
  for (const auto& peer : s.pollers.peers) {
    auto* p = w.gauge("centreon.poller.connected",
                      "1 while the BBDO peer is connected to this Broker", "1");
    set_peer_attributes(p, peer);
    p->set_as_int(peer.connected ? 1 : 0);

    /* The date of a closed connection would read as a current one. */
    if (peer.connected) {
      p = w.gauge("centreon.poller.connected_since",
                  "Time the BBDO peer connected, Unix seconds", "s");
      set_peer_attributes(p, peer);
      p->set_as_int(peer.connected_since);
    }

    /* Both reasons, even at 0, so that a rate exists from the first
     * disconnection. */
    const std::array<std::pair<std::string_view, uint64_t>, 2> reasons{
        {{"graceful", peer.graceful}, {"abnormal", peer.abnormal}}};
    for (const auto& [reason, count] : reasons) {
      p = w.counter("centreon.poller.disconnections",
                    "Disconnections of the BBDO peer since Broker started; "
                    "graceful when the poller announced its stop first",
                    "{disconnection}");
      set_peer_attributes(p, peer);
      set_attribute(p->add_attributes(), "reason", reason);
      p->set_as_int(static_cast<int64_t>(count));
    }
  }

  /* Every health starts at 0: a health without poller is exported as 0, not
   * left at its last value. */
  absl::flat_hash_map<poller_health, int64_t> per_health{
      {poller_health::ok, 0},
      {poller_health::stale, 0},
      {poller_health::disconnected, 0},
      {poller_health::stopped, 0}};
  /* Per poller, including those that reach this Broker through another one and
   * have no peer here. */
  for (const auto& poller : s.pollers.pollers) {
    ++per_health[poller.health];

    auto* p = w.gauge("centreon.poller.running",
                      "1 while Engine announces it is running", "1");
    set_poller_attributes(p, poller.id, poller.name);
    p->set_as_int(poller.running ? 1 : 0);

    /* 0 until the first heartbeat: it would read as 1970. */
    if (poller.last_heartbeat) {
      p = w.gauge("centreon.poller.heartbeat.last_received",
                  "Time Broker received the last heartbeat (InstanceStatus) "
                  "of the poller, Unix seconds",
                  "s");
      set_poller_attributes(p, poller.id, poller.name);
      p->set_as_int(poller.last_heartbeat);
    }

    /* The version is an attribute of a constant metric, so that an upgrade does
     * not start new series for the other metrics. */
    if (!poller.version.empty()) {
      p = w.gauge("centreon.poller.info",
                  "Always 1; its attributes describe the poller", "1");
      set_poller_attributes(p, poller.id, poller.name);
      set_attribute(p->add_attributes(), "centreon.engine.version",
                    poller.version);
      p->set_as_int(1);
    }
  }

  for (const auto& [health, count] : per_health) {
    auto* p = w.gauge("centreon.pollers",
                      "Number of pollers known by this Broker, per health",
                      "{poller}");
    set_attribute(p->add_attributes(), "state", to_string(health));
    p->set_as_int(count);
  }
}

/**
 * @brief Events read, written and errors of a connector endpoint, or of a
 * client of an acceptor when client is set.
 */
void add_event_counters(scope_writer& w,
                        const std::string& endpoint,
                        const std::string* client,
                        const event_counters& c) {
  const std::array<std::pair<std::string_view, uint64_t>, 2> events{
      {{"read", c.read}, {"written", c.written}}};
  for (const auto& [direction, count] : events) {
    auto* p = w.counter("centreon.broker.endpoint.events",
                        "Events the endpoint read from its stream or wrote to "
                        "it",
                        "{event}", c.since);
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", endpoint);
    if (client)
      set_attribute(p->add_attributes(), "centreon.peer.name", *client);
    set_attribute(p->add_attributes(), "direction", direction);
    p->set_as_int(static_cast<int64_t>(count));
  }
  auto* p = w.counter("centreon.broker.endpoint.errors",
                      "Failed connections, lost connections and failed writes "
                      "of the endpoint",
                      "{error}", c.since);
  set_attribute(p->add_attributes(), "centreon.broker.endpoint", endpoint);
  if (client)
    set_attribute(p->add_attributes(), "centreon.peer.name", *client);
  p->set_as_int(static_cast<int64_t>(c.errors));
}

/**
 * @brief Metrics of the stream of an RRD or Lua output, counted since the
 * stream was opened.
 */
void add_module_metrics(scope_writer& w, const endpoint_view& e) {
  auto counter = [&](const std::optional<uint64_t>& value,
                     std::string_view name, std::string_view description,
                     std::string_view unit) {
    if (!value)
      return;
    auto* p = w.counter(name, description, unit, e.stream_since);
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
    p->set_as_int(static_cast<int64_t>(*value));
  };
  counter(e.rrd_updates, "centreon.broker.rrd.updates",
          "Values written to RRD files", "{value}");
  if (e.rrd_rebuilds_pending) {
    auto* p = w.gauge("centreon.broker.rrd.rebuilds.pending",
                      "RRD files being rebuilt", "{file}");
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
    p->set_as_int(static_cast<int64_t>(*e.rrd_rebuilds_pending));
  }
  counter(e.lua_events, "centreon.broker.lua.events",
          "Events given to the Lua script", "{event}");
  counter(e.lua_errors, "centreon.broker.lua.errors",
          "Failures of the filter(), write() or flush() function of the Lua "
          "script",
          "{error}");
}

/**
 * @brief Copy a duration histogram of a SQL connection.
 */
void set_histogram(HistogramDataPoint* p,
                   const SqlConnectionStats::DurationHistogram& h) {
  p->mutable_explicit_bounds()->CopyFrom(h.explicit_bounds());
  p->mutable_bucket_counts()->CopyFrom(h.bucket_counts());
  p->set_count(h.count());
  p->set_sum(h.sum());
}

/**
 * @brief Metrics of this Broker: process, endpoints, muxers, SQL connections
 * and failed exports of these statistics.
 */
void add_broker_metrics(scope_writer& w, const broker_snapshot& s) {
  auto* p = w.gauge("process.uptime", "Seconds since Broker started", "s");
  p->set_as_double(static_cast<double>(s.now - s.start_time));

  p = w.gauge("centreon.broker.thread_pool.size",
              "Number of threads of the Broker thread pool", "{thread}");
  p->set_as_int(static_cast<int64_t>(s.pool_size));

  for (const endpoint_view& e : s.endpoints) {
    p = w.gauge("centreon.broker.endpoint.connected",
                "1 when the endpoint is connected to its peer, or, for an "
                "endpoint that listens, has at least one client",
                "1");
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
    p->set_as_int(e.connected ? 1 : 0);

    p = w.gauge("centreon.broker.endpoint.event_rate",
                "Events read or written by the endpoint per second, over the "
                "last 30 seconds",
                "{event}/s");
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
    p->set_as_double(e.event_rate);

    if (e.last_event) {
      p = w.gauge("centreon.broker.endpoint.last_event",
                  "Time of the last event read or written by the endpoint, "
                  "Unix seconds",
                  "s");
      set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
      p->set_as_int(e.last_event);
    }

    if (e.acceptor) {
      for (const client_view& c : e.clients) {
        add_event_counters(w, e.name, &c.name, c.events);
        if (c.poller_id) {
          p = w.counter("centreon.poller.events.received",
                        "Events received from the poller on this "
                        "connection",
                        "{event}", c.events.since);
          set_poller_attributes(p, c.poller_id, c.poller_name);
          set_attribute(p->add_attributes(), "centreon.peer.name", c.name);
          p->set_as_int(static_cast<int64_t>(c.events.read));
        }
      }
    } else {
      add_event_counters(w, e.name, nullptr, e.events);
    }
    add_module_metrics(w, e);
  }

  /* The datapoints of a metric are told apart by their attributes, not by
   * their order. */
  for (const auto& [name, muxer] : s.processing.muxers()) {
    p = w.gauge("centreon.broker.muxer.queued_events",
                "Events waiting in the muxer of the endpoint, in memory and in "
                "its retention file",
                "{event}");
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", name);
    p->set_as_int(muxer.total_events());

    p = w.gauge("centreon.broker.muxer.unacknowledged_events",
                "Events sent by the muxer of the endpoint and not yet "
                "acknowledged",
                "{event}");
    set_attribute(p->add_attributes(), "centreon.broker.endpoint", name);
    p->set_as_int(muxer.unacknowledged_events());

    if (muxer.has_queue_file()) {
      p = w.gauge("centreon.broker.muxer.retention.progress",
                  "Share of the retention file of the endpoint already read",
                  "1");
      set_attribute(p->add_attributes(), "centreon.broker.endpoint", name);
      p->set_as_double(muxer.queue_file().file_percent_processed() / 100.0);
    }
  }

  for (int i = 0; i < s.sql.connections_size(); ++i) {
    const SqlConnectionStats& c = s.sql.connections(i);
    p = w.gauge("centreon.broker.sql.connection.waiting_tasks",
                "Tasks waiting on the SQL connection", "{task}");
    set_attribute(p->add_attributes(), "centreon.sql.connection.id",
                  static_cast<int64_t>(i));
    p->set_as_int(c.waiting_tasks());

    p = w.gauge("centreon.broker.sql.connection.activity",
                "Share of the time the SQL connection is working", "1");
    set_attribute(p->add_attributes(), "centreon.sql.connection.id",
                  static_cast<int64_t>(i));
    p->set_as_double(c.activity_percent() / 100.0);

    const std::array<std::pair<std::string_view,
                               const SqlConnectionStats::DurationHistogram*>,
                     2>
        durations{{{"query", &c.query_durations()},
                   {"statement", &c.statement_durations()}}};
    for (const auto& [kind, durations] : durations) {
      if (!durations->count())
        continue;
      auto* h = w.histogram("centreon.broker.sql.query.duration",
                            "Duration of the queries or statements of the "
                            "SQL connection",
                            "s");
      set_attribute(h->add_attributes(), "centreon.sql.connection.id",
                    static_cast<int64_t>(i));
      set_attribute(h->add_attributes(), "kind", kind);
      set_histogram(h, *durations);
    }

    for (const auto& [type, count] : c.errors()) {
      p = w.counter("centreon.broker.sql.errors",
                    "Errors returned by the database on the SQL connection",
                    "{error}");
      set_attribute(p->add_attributes(), "centreon.sql.connection.id",
                    static_cast<int64_t>(i));
      set_attribute(p->add_attributes(), "error.type", type);
      p->set_as_int(static_cast<int64_t>(count));
    }
  }

  for (const auto& [code, count] : s.export_failures) {
    p = w.counter("centreon.broker.stats_exporter.export.failures",
                  "Exports of these statistics refused or not delivered",
                  "{export}");
    set_attribute(p->add_attributes(), "rpc.grpc.status_code",
                  static_cast<int64_t>(code));
    p->set_as_int(static_cast<int64_t>(count));
  }
}

}  // namespace

/**
 * @brief Build the request of one export.
 *
 * The resource identifies this Broker: service.name centreon-broker,
 * service.namespace centreon, service.instance.id its broker name,
 * service.version, centreon.broker.poller.id and centreon.broker.poller.name.
 * The datapoint attributes centreon.poller.* name the monitored pollers.
 *
 * @param snapshot data of the export
 * @param nb_points if not null, set to the number of datapoints
 * @return the request
 */
metrics_builder::ExportRequest metrics_builder::build(
    const broker_snapshot& snapshot,
    uint64_t* nb_points) {
  ExportRequest request;
  auto* rm = request.add_resource_metrics();
  auto* resource = rm->mutable_resource();
  set_attribute(resource->add_attributes(), "service.name", "centreon-broker");
  set_attribute(resource->add_attributes(), "service.namespace", "centreon");
  set_attribute(resource->add_attributes(), "service.instance.id",
                snapshot.identity.broker_name);
  set_attribute(resource->add_attributes(), "service.version",
                snapshot.identity.version);
  set_attribute(resource->add_attributes(), "centreon.broker.poller.id",
                static_cast<int64_t>(snapshot.identity.poller_id));
  if (!snapshot.identity.poller_name.empty())
    set_attribute(resource->add_attributes(), "centreon.broker.poller.name",
                  snapshot.identity.poller_name);

  auto* scope = rm->add_scope_metrics();
  scope->mutable_scope()->set_name("centreon.broker.stats_exporter");
  scope->mutable_scope()->set_version(snapshot.identity.version);

  scope_writer w(scope, snapshot.now, snapshot.start_time);
  add_broker_metrics(w, snapshot);
  add_poller_metrics(w, snapshot);
  if (nb_points)
    *nb_points = w.points();
  return request;
}
