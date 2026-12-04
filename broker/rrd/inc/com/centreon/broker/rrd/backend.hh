/**
 * Copyright 2011-2013, 2021-2026 Centreon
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

#ifndef CCB_RRD_BACKEND_HH
#define CCB_RRD_BACKEND_HH

#include <ctime>
#include <deque>
#include <filesystem>
#include <string>
#include <string_view>

#include "bbdo/storage.pb.h"
#include "common/log_v2/log_v2.hh"

namespace com::centreon::broker {

using log_v2 = com::centreon::common::log_v2::log_v2;

namespace rrd {

/**
 * @brief Outcome of backend::update() for one point.
 *
 * RRD only accepts a point after the last update of the file. Such a refusal
 * is not an error for the backend: it is reported here, and the stream decides
 * what to do with the point (duplicate or late point, see stream::write()).
 */
struct update_result {
  /// The point is in the file (or in the rrdcached queue).
  bool written = false;
  /// RRD refused the point: it is not after the last update of the file.
  bool refused = false;
  /// The last update of the file given with the refusal, 0 if unknown.
  time_t last_update = 0;
};

/**
 * @brief Read the last update time in the error message RRD gives when it
 * refuses a point ("illegal attempt to update using time X when last update
 * time is Y (minimum one second step)").
 *
 * @param msg The error message.
 *
 * @return Y, or 0 if the message does not contain it.
 */
time_t last_update_in_refusal(std::string_view msg);

/**
 *  @class backend backend.hh "com/centreon/broker/rrd/backend.hh"
 *  @brief Generic access to RRD files.
 *
 *  Provide a unified access to RRD files. Files can be accessed
 *  either through librrd or with rrdcached.
 *
 *  @see rrd::lib
 *  @see rrd::cached
 */
class backend {
 protected:
  std::shared_ptr<spdlog::logger> _logger;

 public:
  backend() : _logger{log_v2::instance().get(log_v2::RRD)} {}
  backend(backend const& b) = delete;
  virtual ~backend() noexcept = default;
  backend& operator=(backend const& b) = delete;
  virtual void begin() = 0;
  virtual void clean() = 0;
  virtual void close() = 0;
  virtual void commit() = 0;
  virtual void open(const std::filesystem::path& filename) = 0;
  virtual void open(const std::filesystem::path& filename,
                    uint32_t length,
                    time_t from,
                    uint32_t step,
                    Metric_ValueType value_type = Metric_ValueType_GAUGE,
                    bool without_cache = false) = 0;
  virtual void remove(const std::filesystem::path& filename) = 0;

  /**
   * @brief Write one point in the open file.
   *
   * A refusal because the point is too old is returned, not logged. Another
   * error of the file is logged and the point is dropped.
   *
   * @param t Time of the point.
   * @param value Value as RRD reads it ("U" for unknown).
   *
   * @return What happened to the point.
   */
  virtual update_result update(time_t t, std::string const& value) = 0;

  /**
   * @brief Write several points, sorted by time, in the open file (rebuild).
   * A point not after the last update of the file is skipped.
   */
  virtual void update(const std::deque<std::string>& pts) = 0;

  /**
   * @brief Write to the file what rrdcached keeps in memory for it, so that
   * librrd reads it whole. Nothing to do with librrd.
   *
   * @param filename The RRD file.
   *
   * @throw msg_fmt if rrdcached could not flush the file.
   */
  virtual void flush(const std::filesystem::path& filename [[maybe_unused]]) {}
};
}  // namespace rrd

}  // namespace com::centreon::broker

#endif  // !CCB_RRD_BACKEND_HH
