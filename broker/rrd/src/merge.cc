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

#include "com/centreon/broker/rrd/merge.hh"

#include "com/centreon/broker/rrd/exceptions/update.hh"
#include "com/centreon/broker/rrd/lib.hh"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <absl/algorithm/container.h>
#include <absl/cleanup/cleanup.h>

using com::centreon::exceptions::msg_fmt;

namespace com::centreon::broker::rrd {

/**
 * @brief Format a value as RRD reads it, as the direct write does: integers
 * for COUNTER, ABSOLUTE (unsigned) and DERIVE (signed), 100, 75, 0 or U for a
 * status.
 *
 * @param value The metric value, or the Engine state of a status.
 * @param value_type The type of the metric.
 * @param is_status True for a status.
 *
 * @return The value for rrd_update.
 */
std::string rrd_value(double value,
                      Metric_ValueType value_type,
                      bool is_status) {
  if (is_status) {
    switch (static_cast<int>(value)) {
      case 0:
        return "100";
      case 1:
        return "75";
      case 2:
        return "0";
      default:
        return "U";
    }
  }
  switch (value_type) {
    case Metric_ValueType_COUNTER:
    case Metric_ValueType_ABSOLUTE:
      return fmt::format("{}", static_cast<uint64_t>(value));
    case Metric_ValueType_DERIVE:
      return fmt::format("{}", static_cast<int64_t>(value));
    default:
      return fmt::format("{:f}", value);
  }
}

/**
 * @brief Sort points by time and keep one point per time, the last received.
 *
 * rrd_update stops at the first time that is not after the previous one, and
 * would drop all the points after a duplicate. The sort is stable, so that the
 * choice between two points of the same time is the last received, not an
 * arbitrary one.
 *
 * The points are copied once, then sorted and deduplicated in place.
 * std::unique is not used: it keeps the first point of each time.
 *
 * @param points Points in their arrival order.
 *
 * @return The sorted points, without duplicate times.
 */
std::vector<retention_point> sorted_unique(
    const std::vector<retention_point>& points) {
  std::vector<retention_point> retval(points);
  std::stable_sort(retval.begin(), retval.end(),
                   [](const retention_point& a, const retention_point& b) {
                     return a.time < b.time;
                   });
  size_t kept = 0;
  for (const retention_point& p : retval) {
    if (kept && retval[kept - 1].time == p.time)
      retval[kept - 1] = p;
    else
      retval[kept++] = p;
  }
  retval.resize(kept);
  return retval;
}

namespace {
/// Distance between two points, in intervals, from which the time between them
/// is a gap: below, it is the jitter of the checks.
constexpr uint64_t gap_intervals = 2;
}  // namespace

/**
 * @brief Build the updates that write sorted points in a new RRD file, so that
 * rrd_create --source copies them without inventing or losing a row.
 *
 * - An update stands for the whole time since the previous one: a point at
 *   least two intervals after the previous one is preceded by an unknown value
 *   one interval before it, otherwise the heartbeat (10 intervals) would
 *   spread it over the gap before it, and these invented values would replace
 *   real rows of the file. A shorter gap is the jitter of the checks, not a
 *   missing point: an unknown value there would make the next rate of a
 *   COUNTER or DERIVE unknown.
 * - A row is written only once an update passes it: with final_unknown, an
 *   unknown value ends the hour that contains the last point (and its row),
 *   so that the last point is copied and the hourly archive of the merged
 *   file is computed with the merged points.
 * - A primer older than the first point is written first, so that the rate of
 *   a COUNTER or DERIVE starting the batch is known; it is separated from it
 *   by an unknown value under the same rule.
 *
 * @param pts Points sorted by time, without duplicate times.
 * @param primer Point written before pts, if any.
 * @param interval Interval of the data in seconds.
 * @param value_type Type of the metric.
 * @param is_status True for a status.
 * @param final_unknown Add the unknown value that ends the last hour.
 *
 * @return The updates, as "time:value", and the last update the new file must
 * have before them: one interval before the first one (0 without point).
 */
temp_file_updates temp_updates(absl::Span<const retention_point> pts,
                               const std::optional<retention_point>& primer,
                               uint32_t interval,
                               Metric_ValueType value_type,
                               bool is_status,
                               bool final_unknown) {
  temp_file_updates retval;
  if (pts.empty())
    return retval;
  retval.updates.reserve(pts.size() + pts.size() / 4 + 3);

  uint64_t prev;
  if (primer && primer->time < pts.front().time) {
    retval.updates.push_back(
        fmt::format("{}:{}", primer->time,
                    rrd_value(primer->value, value_type, is_status)));
    prev = primer->time;
    retval.start = primer->time - interval;
  } else {
    prev = pts.front().time - interval;
    retval.start = prev;
  }

  for (const retention_point& p : pts) {
    if (p.time - prev >= gap_intervals * interval)
      retval.updates.push_back(fmt::format("{}:U", p.time - interval));
    retval.updates.push_back(fmt::format(
        "{}:{}", p.time, rrd_value(p.value, value_type, is_status)));
    prev = p.time;
  }

  if (final_unknown) {
    uint64_t hour_end = (prev / 3600 + 1) * 3600;
    retval.updates.push_back(
        fmt::format("{}:U", std::max(hour_end, prev + interval)));
  }
  return retval;
}

namespace {

/**
 * @brief fsync a file and give it the mode and group of another one.
 *
 * rrd_create writes without fsync: after a crash of the machine, a renamed
 * file could be empty, and the whole history of the metric lost.
 *
 * @param path The file to sync.
 * @param model The status of the file it replaces, nullptr if none: its mode
 * and group are given to the new file, an error there is only logged.
 * @param logger The logger of the RRD stream.
 * @throw msg_fmt if the file can't be opened or synced.
 */
void _sync_file(const std::filesystem::path& path,
                const struct stat* model,
                const std::shared_ptr<spdlog::logger>& logger) {
  int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0)
    throw msg_fmt("RRD: could not open '{}': {}", path.string(),
                  strerror(errno));
  absl::Cleanup closer = [fd] { ::close(fd); };
  if (model) {
    if (::fchmod(fd, model->st_mode & 07777))
      SPDLOG_LOGGER_ERROR(logger, "RRD: could not set the mode of '{}': {}",
                          path.string(), strerror(errno));
    if (::fchown(fd, -1, model->st_gid))
      SPDLOG_LOGGER_ERROR(logger, "RRD: could not set the group of '{}': {}",
                          path.string(), strerror(errno));
  }
  if (::fsync(fd))
    throw msg_fmt("RRD: could not sync '{}': {}", path.string(),
                  strerror(errno));
}

}  // namespace

/**
 * @brief Merge points refused by RRD into the RRD file, the points of the
 * batch winning over the rows of the file.
 *
 * The caller blocks the writes to the file for the whole merge. Steps:
 * - if the file exists: flush it (rrdcached), read its last update L and its
 *   layout; write the points before L in a temporary file with only the
 *   finest archive (<rrd>.to_merge, see temp_updates()); create <rrd>.tmp
 *   from this file and the RRD file, in this order (the first source wins),
 *   with L as last update, so that the row being filled, the last raw value
 *   and the accumulators of the file are kept; sync it and give it the mode
 *   and group of the file; rename it; write the points after L.
 * - otherwise: create the file from the points, with the parameters of the
 *   request.
 * A point at L is the last point of the file: it is ignored.
 *
 * On error, the RRD file is untouched and the temporary files are removed.
 *
 * @param request The points and the file.
 * @param flush Flushes the file in rrdcached, throws on error.
 * @param logger The RRD logger.
 *
 * @return The number of points merged and the last one.
 * @throw msg_fmt on error.
 */
merge_result merge_into_rrd(
    const merge_request& request,
    const std::function<void(const std::filesystem::path&)>& flush,
    const std::shared_ptr<spdlog::logger>& logger) {
  merge_result result;
  std::vector<retention_point> pts = sorted_unique(request.points);
  if (pts.empty())
    return result;
  result.last_point = pts.back();

  std::filesystem::path to_merge_path = request.rrd_path;
  to_merge_path += ".to_merge";
  std::filesystem::path tmp_path = request.rrd_path;
  tmp_path += ".tmp";
  absl::Cleanup remover = [&to_merge_path, &tmp_path] {
    std::error_code ec;
    std::filesystem::remove(to_merge_path, ec);
    std::filesystem::remove(tmp_path, ec);
  };

  creator file_creator("", 0);
  struct stat file_stat;
  if (::stat(request.rrd_path.c_str(), &file_stat)) {
    if (errno != ENOENT)
      throw msg_fmt("RRD: could not stat '{}': {}", request.rrd_path.string(),
                    strerror(errno));
    // No file: it is created from the points.
    uint32_t interval = effective_interval(request.interval);
    temp_file_updates tmp =
        temp_updates(pts, std::nullopt, interval, request.value_type,
                     request.is_status, false);
    file_creator.create_exact(tmp_path.string(), request.rrd_len, tmp.start,
                              interval, request.value_type, false, {});
    lib::update_or_throw(tmp_path, tmp.updates);
    _sync_file(tmp_path, nullptr, logger);
    if (::rename(tmp_path.c_str(), request.rrd_path.c_str()))
      throw msg_fmt("RRD: could not rename '{}' to '{}': {}", tmp_path.string(),
                    request.rrd_path.string(), strerror(errno));
    result.merged_points = pts.size();
    return result;
  }

  flush(request.rrd_path);
  time_t last_update = lib::last_update(request.rrd_path);
  if (last_update < 0)
    throw msg_fmt("RRD: could not read the last update of '{}'",
                  request.rrd_path.string());
  rrd_params params = lib::info(request.rrd_path);

  // pts is sorted: the points before L are a prefix of it.
  auto first_not_before =
      absl::c_partition_point(pts, [last_update](const retention_point& p) {
        return p.time < static_cast<uint64_t>(last_update);
      });
  absl::Span<const retention_point> before(pts.data(),
                                           first_not_before - pts.begin());
  std::vector<std::string> after;
  for (auto it = first_not_before; it != pts.end(); ++it) {
    if (it->time > static_cast<uint64_t>(last_update))
      after.push_back(fmt::format(
          "{}:{}", it->time,
          rrd_value(it->value, params.value_type, request.is_status)));
    else
      SPDLOG_LOGGER_DEBUG(
          logger,
          "RRD: point at {} of '{}' is the last update of the file, ignored",
          it->time, request.rrd_path.string());
  }

  if (!before.empty()) {
    std::optional<retention_point> primer;
    if (!request.is_status && (params.value_type == Metric_ValueType_COUNTER ||
                               params.value_type == Metric_ValueType_DERIVE))
      primer = request.primer;
    temp_file_updates to_merge =
        temp_updates(before, primer, params.interval, params.value_type,
                     request.is_status, true);
    file_creator.create_exact(to_merge_path.string(), params.rrd_len,
                              to_merge.start, params.interval,
                              params.value_type, true, {});
    lib::update_or_throw(to_merge_path, to_merge.updates);
    file_creator.create_exact(
        tmp_path.string(), params.rrd_len, last_update, params.interval,
        params.value_type, false,
        {to_merge_path.string(), request.rrd_path.string()});
    _sync_file(tmp_path, &file_stat, logger);
    if (::rename(tmp_path.c_str(), request.rrd_path.c_str()))
      throw msg_fmt("RRD: could not rename '{}' to '{}': {}", tmp_path.string(),
                    request.rrd_path.string(), strerror(errno));
  }
  lib::update_or_throw(request.rrd_path, after);
  result.merged_points = before.size() + after.size();
  return result;
}

}  // namespace com::centreon::broker::rrd
