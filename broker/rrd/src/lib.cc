/**
 * Copyright 2011-2013,2015,2017,2026 Centreon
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

#include "com/centreon/broker/rrd/lib.hh"

#include <fcntl.h>
#include <rrd.h>
#include <unistd.h>

#include <absl/container/flat_hash_map.h>
#include <absl/strings/numbers.h>
#include <cctype>
#include <cerrno>

#include "bbdo/storage/metric.hh"
#include "com/centreon/broker/rrd/exceptions/open.hh"
#include "com/centreon/broker/rrd/exceptions/update.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::rrd;

/**
 *  Constructor.
 *
 *  @param[in] tmpl_path  The template path.
 *  @param[in] cache_size The maximum number of cache element.
 */
lib::lib(std::filesystem::path tmpl_path, uint32_t cache_size)
    : _creator(std::move(tmpl_path), cache_size) {}

/**
 *  @brief Initiates the bulk load of multiple commands.
 *
 *  With the librrd backend, this method does nothing.
 */
void lib::begin() {}

/**
 *  Clean the template cache.
 */
void lib::clean() {
  _creator.clear();
}

/**
 *  Close the RRD file.
 */
void lib::close() {
  _filename.clear();
}

/**
 *  @brief Commit transaction started with begin().
 *
 *  With the librrd backend, the method does nothing.
 */
void lib::commit() {}

/**
 *  Open a RRD file which already exists.
 *
 *  @param[in] filename Path to the RRD file.
 */
void lib::open(const std::filesystem::path& filename) {
  // Close previous file.
  this->close();

  // Check that the file exists.
  if (access(filename.c_str(), F_OK))
    throw exceptions::open("RRD: file '{}' does not exist", filename.string());

  // Remember information for further operations.
  _filename = filename;
}

/**
 *  Open a RRD file and create it if it does not exists.
 *
 *  @param[in] filename   Path to the RRD file.
 *  @param[in] length     Duration in seconds that the RRD file should
 *                        retain.
 *  @param[in] from       Timestamp of the first record.
 *  @param[in] step       Time interval between each record.
 *  @param[in] value_type Type of the metric.
 */
void lib::open(const std::filesystem::path& filename,
               uint32_t length,
               time_t from,
               uint32_t step,
               Metric_ValueType value_type,
               bool without_cache) {
  // Close previous file.
  this->close();

  // Remember informations for further operations.
  _filename = filename;
  _creator.create(filename.string(), length, from, step, value_type,
                  without_cache);
}

/**
 *  Remove the RRD file.
 *
 *  @param[in] filename Path to the RRD file.
 */
void lib::remove(const std::filesystem::path& filename) {
  if (::remove(filename.c_str())) {
    char const* msg(strerror(errno));
    SPDLOG_LOGGER_ERROR(_logger, "RRD: could not remove file '{}': {}",
                        filename.string(), msg);
  } else
    SPDLOG_LOGGER_INFO(_logger, "remove file {}", filename.string());
}

/**
 *  Update the RRD file with new value.
 *
 *  @param[in] t     Timestamp of value.
 *  @param[in] value Associated value.
 *
 *  @return What happened to the point, see backend::update().
 */
update_result lib::update(time_t t, const std::string& value) {
  update_result result;
  // Build argument string.
  if (value == "") {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: ignored update non-float value '{}' in file '{}'",
                        value, _filename.string());
    return result;
  }

  std::string arg(fmt::format("{}:{}", t, value));

  // Set argument table.
  char const* argv[2];
  argv[0] = arg.c_str();
  argv[1] = nullptr;

  // Debug message.
  SPDLOG_LOGGER_DEBUG(_logger, "RRD: updating file '{}' ({})",
                      _filename.string(), argv[0]);

  // Update RRD file.
  rrd_clear_error();
  if (rrd_update_r(_filename.c_str(), nullptr, sizeof(argv) / sizeof(*argv) - 1,
                   argv)) {
    char const* msg(rrd_get_error());
    if (!strstr(msg, "illegal attempt to update using time")) {
      SPDLOG_LOGGER_ERROR(_logger,
                          "RRD: failed to update value in file '{}': {}",
                          _filename.string(), msg);
    } else {
      result.refused = true;
      result.last_update = last_update_in_refusal(msg);
    }
  } else
    result.written = true;
  return result;
}

/**
 * @brief Read the last update time in the error message RRD gives when it
 * refuses a point.
 *
 * librrd gives whole seconds ("... is 1796151960 (minimum ..."), rrdcached
 * adds a fractional part ("... is 1796151960.000000 (minimum ..."), which is
 * ignored.
 *
 * @param msg The error message.
 *
 * @return The last update time, or 0 if the message does not contain it.
 */
time_t com::centreon::broker::rrd::last_update_in_refusal(
    std::string_view msg) {
  static constexpr std::string_view marker{"when last update time is "};
  auto pos = msg.find(marker);
  if (pos == std::string_view::npos)
    return 0;
  msg.remove_prefix(pos + marker.size());
  msg = msg.substr(0, msg.find_first_of(" ."));
  time_t retval;
  return absl::SimpleAtoi(msg, &retval) ? retval : 0;
}

/**
 * @brief Write several points to the open RRD file in one call (rebuild).
 *
 * A point not more recent than the last update of the file is skipped
 * (RRD_SKIP_PAST_UPDATES). Without this flag, librrd stops at the first such
 * point and drops it with every point after it, even the more recent ones.
 *
 * @param pts The points, as "time:value", in chronological order.
 */
void lib::update(const std::deque<std::string>& pts) {
  std::vector<const char*> argv;
  argv.reserve(pts.size() + 1);
  for (const std::string& pt : pts) {
    SPDLOG_LOGGER_TRACE(_logger, "insertion of {} in rrd file", pt);
    argv.push_back(pt.c_str());
  }
  argv.push_back(nullptr);
  rrd_clear_error();
  if (rrd_updatex_r(_filename.c_str(), nullptr, RRD_SKIP_PAST_UPDATES,
                    static_cast<int>(pts.size()), argv.data()))
    SPDLOG_LOGGER_ERROR(_logger, "RRD: failed to update value in file '{}': {}",
                        _filename.string(), rrd_get_error());
}

/**
 * @brief Write several points, sorted by time and all after the last update
 * of the file, in one call.
 *
 * @param filename The RRD file.
 * @param pts The points, as "time:value".
 *
 * @throw exceptions::update if librrd refuses one of them: librrd then drops
 * it and every point after it.
 */
void lib::update_or_throw(const std::filesystem::path& filename,
                          const std::vector<std::string>& pts) {
  if (pts.empty())
    return;
  std::vector<const char*> argv;
  argv.reserve(pts.size() + 1);
  for (const std::string& pt : pts)
    argv.push_back(pt.c_str());
  argv.push_back(nullptr);
  rrd_clear_error();
  if (rrd_update_r(filename.c_str(), nullptr, static_cast<int>(pts.size()),
                   argv.data()))
    throw exceptions::update("RRD: failed to update file '{}': {}",
                             filename.string(), rrd_get_error());
}

/**
 * @brief Read the last update time of an RRD file, that is the time of the
 * last rrd_update accepted on it. A point at this time or before is refused.
 *
 * With rrdcached, the file may not contain the last updates yet: it must be
 * flushed first (backend::flush()).
 *
 * @param filename The RRD file path.
 *
 * @return The last update time, -1 if the file can't be opened or read.
 */
time_t lib::last_update(const std::filesystem::path& filename) {
  unsigned long ds_cnt = 0;
  char** ds_names = nullptr;
  char** last_ds = nullptr;

  time_t last_update;
  rrd_clear_error();
  if (rrd_lastupdate_r(filename.c_str(), &last_update, &ds_cnt, &ds_names,
                       &last_ds))
    return -1;
  for (unsigned long i = 0; i < ds_cnt; i++) {
    free(ds_names[i]);
    free(last_ds[i]);
  }
  free(ds_names);
  free(last_ds);
  return last_update;
}

/**
 * @brief Read the layout of an RRD file created by creator: interval,
 * retention and value type, without its data.
 *
 * creator creates files with a base step of 1 s: the interval is the
 * pdp_per_row of the first archive. It adds one row to each archive, removed
 * here so that a file created with these parameters has the same size.
 *
 * @param filename The RRD file.
 *
 * @return The parameters.
 * @throw exceptions::open if the file can't be read.
 */
rrd_params lib::info(const std::filesystem::path& filename) {
  rrd_params result;

  rrd_clear_error();
  rrd_info_t* info = rrd_info_r(const_cast<char*>(filename.c_str()));
  if (!info)
    throw exceptions::open("RRD: could not read the header of '{}': {}",
                           filename.string(), rrd_get_error());

  uint32_t step = 0;
  absl::flat_hash_map<int, uint32_t> rra_pdp_per_row;
  absl::flat_hash_map<int, uint32_t> rra_rows;

  for (rrd_info_t* it = info; it; it = it->next) {
    std::string_view key{it->key};
    if (key == "step" && it->type == RD_I_CNT)
      step = static_cast<uint32_t>(it->value.u_cnt);
    else if (key == "ds[value].type" && it->type == RD_I_STR) {
      std::string_view type{it->value.u_str};
      if (type == "COUNTER")
        result.value_type = Metric_ValueType_COUNTER;
      else if (type == "DERIVE")
        result.value_type = Metric_ValueType_DERIVE;
      else if (type == "ABSOLUTE")
        result.value_type = Metric_ValueType_ABSOLUTE;
    } else if (it->type == RD_I_CNT) {
      // sscanf returns 1 as soon as %d is read, even if the end of the key
      // differs (rra[0].cur_row...): %n checks that the whole key matched.
      int rra_idx = -1;
      int end = 0;
      if (std::sscanf(it->key, "rra[%d].pdp_per_row%n", &rra_idx, &end) == 1 &&
          end > 0 && it->key[end] == '\0')
        rra_pdp_per_row[rra_idx] = static_cast<uint32_t>(it->value.u_cnt);
      else if (std::sscanf(it->key, "rra[%d].rows%n", &rra_idx, &end) == 1 &&
               end > 0 && it->key[end] == '\0')
        rra_rows[rra_idx] = static_cast<uint32_t>(it->value.u_cnt);
    }
  }
  rrd_info_free(info);

  auto base_rra = rra_pdp_per_row.find(0);
  if (step == 0 || base_rra == rra_pdp_per_row.end() || base_rra->second == 0)
    throw exceptions::open("RRD: unexpected layout in '{}'", filename.string());

  for (auto& [idx, pdp] : rra_pdp_per_row) {
    auto rows_it = rra_rows.find(idx);
    if (rows_it != rra_rows.end() && rows_it->second > 1)
      result.rrd_len =
          std::max(result.rrd_len, step * pdp * (rows_it->second - 1));
  }
  result.interval = step * base_rra->second;
  return result;
}
