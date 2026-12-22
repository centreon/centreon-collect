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

#ifndef CCB_RRD_MERGE_HH
#define CCB_RRD_MERGE_HH

#include "bbdo/storage.pb.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <absl/types/span.h>

namespace com::centreon::broker::rrd {

/**
 * @brief A point of a metric or of a status kept in the retention.
 *
 * For a status, value is the Engine state (0 OK, 1 WARNING, 2 CRITICAL, other
 * unknown).
 */
struct retention_point {
  uint64_t time;
  double value;
};

/**
 * @brief Interval of a metric or status: without interval, it is taken as
 * checked every 60 seconds.
 *
 * @param interval The interval in seconds, 0 if unknown.
 *
 * @return The interval, or 60 if it is 0.
 */
inline uint32_t effective_interval(uint32_t interval) {
  return interval ? interval : 60;
}

/**
 * @brief What a merge needs: the points refused by RRD and the parameters to
 * create the file if it does not exist.
 */
struct merge_request {
  std::filesystem::path rrd_path;
  bool is_status = false;
  uint32_t interval = 0;
  uint32_t rrd_len = 0;
  Metric_ValueType value_type = Metric_ValueType_GAUGE;
  /// Points in their arrival order.
  std::vector<retention_point> points;
  /// Last point of the previous merge of a COUNTER or DERIVE metric.
  std::optional<retention_point> primer;
};

/**
 * @brief Outcome of a successful merge.
 */
struct merge_result {
  /// Number of distinct times written.
  size_t merged_points = 0;
  /// Last point of the batch, the primer of the next merge.
  std::optional<retention_point> last_point;
};

std::string rrd_value(double value,
                      Metric_ValueType value_type,
                      bool is_status);

std::vector<retention_point> sorted_unique(
    const std::vector<retention_point>& points);

/**
 * @brief The updates of a temporary file and the last update it must have
 * before them.
 */
struct temp_file_updates {
  time_t start = 0;
  std::vector<std::string> updates;
};

temp_file_updates temp_updates(absl::Span<const retention_point> pts,
                               const std::optional<retention_point>& primer,
                               uint32_t interval,
                               Metric_ValueType value_type,
                               bool is_status,
                               bool final_unknown);

merge_result merge_into_rrd(
    const merge_request& request,
    const std::function<void(const std::filesystem::path&)>& flush,
    const std::shared_ptr<spdlog::logger>& logger);

}  // namespace com::centreon::broker::rrd

#endif  // !CCB_RRD_MERGE_HH
