/**
* Copyright 2023 Centreon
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

#include "com/centreon/broker/sql/stats.hh"

#include <errmsg.h>
#include <mysqld_error.h>

using namespace com::centreon::broker::sql;

const std::vector<stats::stat_query>& stats::get_stat_query() const {
  return _stat_query;
}

float stats::average_query_duration() const {
  float retval = 0.0f;
  if (!_query_duration.empty()) {
    for (float d : _query_duration)
      retval += d;
    retval /= _query_duration.size();
  }
  return retval;
}

const std::vector<stats::stat_statement>& stats::get_stat_stmt() const {
  return _stat_stmt;
}

float stats::average_stmt_duration() const {
  float retval = 0.0f;
  if (!_stmt_duration.empty()) {
    for (float d : _stmt_duration)
      retval += d;
    retval /= _stmt_duration.size();
  }
  return retval;
}

/**
 * @brief Returns two averages:
 * * the average duration of a loop in seconds.
 * * the average activity in percents during a loop.
 * @return an average loop.
 */
stats::loop stats::average_loop() const {
  stats::loop retval{0, 0};

  if (!_loop.empty()) {
    for (auto& s : _loop) {
      retval.duration += s.duration;
      retval.activity_percent += s.activity_percent * s.duration;
    }
    /* We compute activity_percent at first because we need the whole
     * duration */
    retval.activity_percent /= retval.duration;
    /* Then we can compute the average duration */
    retval.duration /= _loop.size();
  }
  return retval;
}

/**
 * @brief Count a duration in its bucket.
 *
 * @param seconds duration of a query or a statement
 */
void stats::duration_histogram::add(double seconds) noexcept {
  size_t i = 0;
  while (i < bounds.size() && seconds > bounds[i])
    ++i;
  ++_counts[i];
  ++_count;
  _sum += seconds;
}

/**
 * @brief Kind of a MariaDB/MySQL error code.
 *
 * @param code mysql_errno() or mysql_stmt_errno()
 * @return connection_lost, deadlock, timeout or other
 */
stats::error_type stats::error_type_of(unsigned code) noexcept {
  switch (code) {
    case CR_CONNECTION_ERROR:
    case CR_CONN_HOST_ERROR:
    case CR_SERVER_GONE_ERROR:
    case CR_SERVER_LOST:
    case ER_CONNECTION_KILLED:
    /* The server changed behind a virtual IP: see
     * mysql_connection::_server_error. */
    case ER_UNKNOWN_STMT_HANDLER:
      return connection_lost;
    case ER_LOCK_DEADLOCK:
      return deadlock;
    case ER_LOCK_WAIT_TIMEOUT:
    case ER_STATEMENT_TIMEOUT:
      return timeout;
    default:
      return other;
  }
}

/**
 * @brief Name of an error kind, as exported.
 */
const char* stats::error_type_name(error_type type) noexcept {
  switch (type) {
    case connection_lost:
      return "connection_lost";
    case deadlock:
      return "deadlock";
    case timeout:
      return "timeout";
    default:
      return "other";
  }
}

/**
 * @brief Count an error returned by the database.
 *
 * @param code mysql_errno() or mysql_stmt_errno()
 */
void stats::count_error(unsigned code) noexcept {
  ++_errors[error_type_of(code)];
}
