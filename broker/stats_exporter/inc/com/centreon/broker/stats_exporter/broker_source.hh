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
  size_t pool_size() const override;
  broker_identity identity() const override;
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_BROKER_SOURCE_HH
