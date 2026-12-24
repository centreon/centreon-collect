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

#ifndef CCB_STATS_EXPORTER_BROKER_SOURCE_HH
#define CCB_STATS_EXPORTER_BROKER_SOURCE_HH

#include <nlohmann/json.hpp>

#include "broker.pb.h"
#include "com/centreon/broker/stats_exporter/poller_registry.hh"

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Identity of this Broker, put on the resource of every export.
 */
struct broker_identity {
  std::string broker_name;
  uint64_t poller_id = 0;
  std::string poller_name;
  std::string version;
};

/**
 * @brief Events and errors of a connector or of a client of an acceptor,
 * counted since `since`.
 */
struct event_counters {
  time_t since = 0;
  uint64_t read = 0;
  uint64_t written = 0;
  uint64_t errors = 0;
};

/**
 * @brief A client connected to an acceptor endpoint.
 */
struct client_view {
  /* Broker name of the peer, or the name of the connection when the peer is
   * not known (BBDO negotiation not done). */
  std::string name;
  /* Poller of the peer, 0 when unknown. */
  uint64_t poller_id = 0;
  std::string poller_name;
  /* "engine", "broker", "map", or empty when unknown. */
  std::string type;
  bool connected = false;
  /* since is the time of the connection. */
  event_counters events;
};

/**
 * @brief Health of one endpoint (input or output) of this Broker.
 */
struct endpoint_view {
  std::string name;
  /* An acceptor listens and has clients; a connector opens its stream. */
  bool acceptor = false;
  /* A connector is connected to its peer; an acceptor has at least one
   * connected client. */
  bool connected = false;
  /* Time of the last event the endpoint, or one of its clients, read or
   * wrote, Unix seconds; 0 when none yet. */
  time_t last_event = 0;
  /* Events per second over the last 30 seconds, clients included. */
  double event_rate = 0;
  /* A connector only, since the creation of the endpoint. */
  event_counters events;
  /* An acceptor only. */
  std::vector<client_view> clients;
  /* Time the current stream of a connector was opened: the counters of the
   * stream below start then. */
  time_t stream_since = 0;
  /* RRD output: values written, and files being rebuilt. */
  std::optional<uint64_t> rrd_updates;
  std::optional<uint64_t> rrd_rebuilds_pending;
  /* Lua output: events given to the script, and failures of the script. */
  std::optional<uint64_t> lua_events;
  std::optional<uint64_t> lua_errors;
};

std::vector<endpoint_view> endpoints_from_stats(
    const std::vector<nlohmann::json>& stats);

/**
 * @brief What the stream reads from Broker at each export.
 *
 * Separated from the Broker singletons so that the stream is tested without a
 * running cbd.
 */
class broker_source {
 public:
  virtual ~broker_source() = default;

  /** @brief The BBDO peers connected now. */
  virtual std::vector<peer_view> peers() const = 0;
  /** @brief A copy of the muxer and SQL statistics, taken under their lock. */
  virtual void stats(ProcessingStats* processing,
                     SqlManagerStats* sql) const = 0;
  /** @brief The endpoints and their health; empty when they are busy. */
  virtual std::vector<endpoint_view> endpoints() const = 0;
  /** @brief Number of threads of the asio pool. */
  virtual size_t pool_size() const = 0;
  virtual broker_identity identity() const = 0;
};

/**
 * @brief broker_source reading config::applier::state, stats::center and
 * common::pool.
 */
class live_source : public broker_source {
 public:
  std::vector<peer_view> peers() const override;
  void stats(ProcessingStats* processing, SqlManagerStats* sql) const override;
  std::vector<endpoint_view> endpoints() const override;
  size_t pool_size() const override;
  broker_identity identity() const override;
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_BROKER_SOURCE_HH
