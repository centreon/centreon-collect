/**
 * Copyright 2020-2026 Centreon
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

#ifndef CCB_RRD_CACHED_HH
#define CCB_RRD_CACHED_HH

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "com/centreon/broker/rrd/exceptions/open.hh"
#include "com/centreon/broker/rrd/exceptions/update.hh"
#include "com/centreon/broker/rrd/lib.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon;
using namespace com::centreon::exceptions;
using log_v2 = com::centreon::common::log_v2::log_v2;

namespace com::centreon::broker::rrd {

/**
 * @brief Access to RRD files through rrdcached.
 *
 * The stream writes from its failover thread; the merges of the retention
 * flush a file from a pool thread (flush()): the socket is guarded by
 * _socket_m.
 */
template <typename T>
class cached : public backend {
  asio::io_context _io_context;
  bool _batch;
  lib _lib;
  absl::Mutex _socket_m;
  T _socket ABSL_GUARDED_BY(_socket_m);
  std::filesystem::path _filename;

  /**
   *  Send data to rrdcached.
   *
   *  @param[in] command Command to send.
   *  @param[in] filename The file concerned, for the error message.
   *
   *  @throw exceptions::update if rrdcached answers an error, msg_fmt if the
   *  connection fails.
   */
  void _send_to_cached(const std::string& command,
                       const std::filesystem::path& filename)
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(_socket_m) {
    boost::system::error_code err;

    asio::write(_socket, asio::buffer(command), asio::transfer_all(), err);

    if (err)
      throw msg_fmt("RRD: error while sending command to rrdcached: {}",
                    err.message());

    // Read response.
    if (!_batch) {
      asio::streambuf stream;
      std::string line;

      asio::read_until(_socket, stream, '\n', err);

      if (err)
        throw msg_fmt("RRD: error while getting response from rrdcached: {}",
                      err.message());

      std::istream is(&stream);
      std::getline(is, line);

      int lines;
      try {
        lines = std::stoi(line);
      } catch (...) {
        lines = -1;
      }

      if (lines < 0)
        throw broker::rrd::exceptions::update(
            "RRD: rrdcached query failed on file '{}' ({}): {}",
            filename.string(), command, line);
      while (lines > 0) {
        asio::read_until(_socket, stream, '\n', err);
        if (err)
          throw msg_fmt(
              "RRD: error while getting response from rrdcached for file "
              "'{}': {}",
              filename.string(), err.message());

        std::istream is(&stream);
        std::getline(is, line);
        --lines;
      }
    }
  }

 public:
  cached(std::filesystem::path tmpl_path, uint32_t cache_size)
      : _batch{false},
        _lib{std::move(tmpl_path), cache_size},
        _socket{_io_context} {}
  /**
   * @brief Open an RRD file which already exists.
   *
   * @param filename Path to the RRD file.
   */
  void open(const std::filesystem::path& filename) override {
    // Close previous file.
    this->close();

    // Check that the file exists.
    if (access(filename.c_str(), F_OK))
      throw broker::rrd::exceptions::open("RRD: file '{}' does not exist",
                                          filename.string());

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
  void open(const std::filesystem::path& filename,
            uint32_t length,
            time_t from,
            uint32_t step,
            Metric_ValueType value_type = Metric_ValueType_GAUGE,
            bool without_cache = false) override {
    // Close previous file.
    this->close();

    // Remember informations for further operations.
    _filename = filename;

    /* We are unfortunately forced to use librrd to create RRD file as
    ** rrdcached does not support RRD file creation.
    */
    _lib.open(filename, length, from, step, value_type, without_cache);
  }

  /**
   * @brief Close the current RRD file.
   */
  void close() override {
    _filename.clear();
    _batch = false;
  }

  /**
   * @brief Clear the template cache.
   */
  void clean() override { _lib.clean(); }

  /**
   *  Remove the RRD file.
   *
   *  @param[in] filename Path to the RRD file.
   */
  void remove(const std::filesystem::path& filename) override {
    // Build rrdcached command.
    SPDLOG_LOGGER_TRACE(_logger, "RRD: FORGET the {} file", filename.string());
    std::string cmd(fmt::format("FORGET {}\n", filename.string()));

    try {
      absl::MutexLock lck(_socket_m);
      _send_to_cached(cmd, filename);
    } catch (msg_fmt const& e) {
      SPDLOG_LOGGER_ERROR(_logger, "{}", e.what());
    }

    if (::remove(filename.c_str()))
      SPDLOG_LOGGER_ERROR(_logger, "RRD: could not remove file '{}': {}",
                          filename.string(), strerror(errno));
  }

  /**
   *  Initiates the bulk load of multiple commands.
   */
  void begin() override {
    // Send BATCH command to rrdcached.
    absl::MutexLock lck(_socket_m);
    _batch = true;
    _send_to_cached("BATCH\n", _filename);
  }

  /**
   *  Connect to a local socket.
   *
   *  @param[in] name Socket name.
   */
  void connect_local(std::string const& name) {
    // Create socket object.
    asio::local::stream_protocol::endpoint ep(name);

    try {
      absl::MutexLock lck(_socket_m);
      _socket.connect(ep);
    } catch (boost::system::system_error const& se) {
      throw msg_fmt("RRD: could not connect to local socket '{}: {}", name,
                    se.what());
    }
  }

  /**
   *  Connect to a remote server.
   *
   *  @param[in] address Server address.
   *  @param[in] port    Port to connect to.
   */
  void connect_remote(const std::string& address, uint16_t port) {
    asio::ip::tcp::resolver resolver{_io_context};
    boost::system::error_code ec;
    asio::ip::tcp::resolver::results_type endpoints =
        resolver.resolve(address, std::to_string(port), ec);
    if (ec) {
      throw msg_fmt(
          "RRD: could not resolve remove server '{}"
          ":{} : {}",
          address, port, ec.message());
    }

    absl::MutexLock lck(_socket_m);
    asio::connect(_socket, endpoints, ec);
    if (ec) {
      throw msg_fmt(
          "RRD: could not connect to remote server '{}"
          ":{} : {}",
          address, port, ec.message());
    }
    asio::socket_base::keep_alive option{true};
    _socket.set_option(option, ec);
    if (ec) {
      throw msg_fmt(
          "RRD: could not set keep alive option on socket '{}"
          ":{} : {}",
          address, port, ec.message());
    }
  }

  /**
   *  Commit current transaction.
   */
  void commit() override {
    if (_batch) {
      // Send a . on the line to indicate that transaction is over.
      absl::MutexLock lck(_socket_m);
      _batch = false;
      _send_to_cached(".\n", _filename);
    }
  }

  /**
   *  Update the RRD file with new value.
   *
   *  @param[in] t     Timestamp of value.
   *  @param[in] value Associated value.
   *
   *  @return What happened to the point, see backend::update().
   *  @throw msg_fmt if the connection to rrdcached fails.
   */
  update_result update(time_t t, std::string const& value) override {
    // Build rrdcached command.
    std::string cmd(
        fmt::format("UPDATE {} {}:{}\n", _filename.string(), t, value));

    // Send command.
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: updating file '{}' ({})",
                        _filename.string(), cmd);
    update_result result;
    try {
      absl::MutexLock lck(_socket_m);
      _send_to_cached(cmd, _filename);
      result.written = true;
    } catch (const broker::rrd::exceptions::update& e) {
      if (strstr(e.what(), "illegal attempt to update using time")) {
        result.refused = true;
        result.last_update = last_update_in_refusal(e.what());
      } else
        SPDLOG_LOGGER_ERROR(_logger,
                            "RRD: failed to update value in file '{}': {}",
                            _filename.string(), e.what());
    }
    return result;
  }

  /**
   * @brief Write several points of a rebuild in the open file.
   *
   * rrdcached stops an UPDATE at its first refused value and drops the
   * following ones, and a rebuild may give the same time twice: the points
   * are written by librrd, which skips the refused ones, after rrdcached has
   * written what it keeps for the file.
   *
   * @param pts The points, as "time:value", in chronological order.
   */
  void update(const std::deque<std::string>& pts) override {
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: updating file '{}' with {} values",
                        _filename.string(), pts.size());
    try {
      flush(_filename);
      _lib.open(_filename);
      _lib.update(pts);
    } catch (const broker::rrd::exceptions::update& e) {
      SPDLOG_LOGGER_ERROR(_logger, "RRD: failed to update file '{}': {}",
                          _filename.string(), e.what());
    }
  }

  /**
   * @brief Make rrdcached write what it keeps for a file.
   *
   * @param filename The RRD file.
   *
   * @throw msg_fmt if rrdcached could not flush the file.
   */
  void flush(const std::filesystem::path& filename) override {
    SPDLOG_LOGGER_TRACE(_logger, "RRD: flushing file '{}'", filename.string());
    absl::MutexLock lck(_socket_m);
    _send_to_cached(fmt::format("FLUSH {}\n", filename.string()), filename);
  }
};

}  // namespace com::centreon::broker::rrd

#endif /* !CCB_RRD_CACHED_HH */
