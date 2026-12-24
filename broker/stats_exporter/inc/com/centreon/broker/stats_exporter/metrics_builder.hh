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

#ifndef CCB_STATS_EXPORTER_METRICS_BUILDER_HH
#define CCB_STATS_EXPORTER_METRICS_BUILDER_HH

#include "com/centreon/broker/stats_exporter/broker_source.hh"
#include "opentelemetry/proto/collector/metrics/v1/metrics_service.pb.h"

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Everything one export carries, gathered by the stream.
 */
struct broker_snapshot {
  broker_identity identity;
  /* Broker times, in seconds. */
  time_t start_time = 0;
  time_t now = 0;
  size_t pool_size = 0;
  ProcessingStats processing;
  SqlManagerStats sql;
  std::vector<endpoint_view> endpoints;
  registry_snapshot pollers;
  /* Failed exports since start, by gRPC status code. */
  absl::flat_hash_map<int, uint64_t> export_failures;
};

/**
 * @brief Build the OTLP request of one export: one resource (this Broker),
 * one scope, one metric per name with a datapoint per attribute set. The
 * metric names are listed in broker/doc/doc-stats-exporter.md.
 */
class metrics_builder {
 public:
  using ExportRequest = ::opentelemetry::proto::collector::metrics::v1::
      ExportMetricsServiceRequest;

  static ExportRequest build(const broker_snapshot& snapshot,
                             uint64_t* nb_points = nullptr);
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_METRICS_BUILDER_HH
