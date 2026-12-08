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

#ifndef CCB_STATS_EXPORTER_EXPORTER_CONFIG_HH
#define CCB_STATS_EXPORTER_EXPORTER_CONFIG_HH

#include "com/centreon/common/grpc/grpc_config.hh"

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Configuration of a stats_exporter output, read from its endpoint
 * parameters by factory::parse_config.
 */
struct exporter_config {
  using pointer = std::shared_ptr<const exporter_config>;

  /* gRPC channel to the collector: endpoint, TLS, compression, keepalive. */
  com::centreon::common::grpc::grpc_config::pointer grpc;
  /* Seconds between two exports. */
  uint32_t export_interval = 30;
  /* Deadline of an export, in seconds. */
  uint32_t export_timeout = 10;
  /* A poller whose last heartbeat is older than this many seconds is stale.
   * Engine sends one every instance_heartbeat_interval, 30 s by default. */
  uint32_t stale_after = 90;
  /* A poller not heard of for this many seconds is forgotten, so that a
   * poller removed from the configuration stops counting as unhealthy.
   * 0 keeps pollers forever. */
  uint32_t forget_after = 7 * 24 * 3600;
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_EXPORTER_CONFIG_HH
