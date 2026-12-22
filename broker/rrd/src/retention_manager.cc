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

#include "com/centreon/broker/rrd/retention_manager.hh"

#include "bbdo/storage.pb.h"
#include "rrd_retention.pb.h"

#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/log_v2/log_v2.hh"

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <fstream>
#include <limits>

#include <absl/algorithm/container.h>
#include <absl/cleanup/cleanup.h>
#include <absl/strings/match.h>
#include <absl/strings/numbers.h>
#include <fmt/ranges.h>
#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/io/zero_copy_stream_impl.h>
#include <google/protobuf/wire_format_lite.h>
#include <boost/asio/post.hpp>
#include <nlohmann/json.hpp>

namespace com::centreon::broker::rrd {

using com::centreon::common::log_v2::log_v2;
using com::centreon::exceptions::msg_fmt;
using google::protobuf::internal::WireFormatLite;

namespace {
/// Memory counted for a buffer besides its points: the buffer, its entry in
/// the table.
constexpr uint64_t buffer_overhead = 256;
}  // namespace

/**
 * @brief Lock the file of a metric or a status, waiting for the end of its
 * merge if one runs.
 *
 * @param mgr The retention manager.
 * @param k The metric or status.
 */
retention_manager::merge_guard::merge_guard(retention_manager* mgr,
                                            const key& k)
    : _mgr{mgr}, _key{k} {
  mgr->_merging_key_m.LockWhen(absl::Condition(this, &merge_guard::_file_free));
}

/**
 * @brief Destructor: merges can start again on the file.
 */
retention_manager::merge_guard::~merge_guard() noexcept {
  _mgr->_merging_key_m.unlock();
}

/**
 * @brief Tell if the file of the lock is not being merged.
 *
 * @return true if no merge runs on the key of this lock.
 */
bool retention_manager::merge_guard::_file_free() const {
  return !_mgr->_merging_key || *_mgr->_merging_key != _key;
}

/**
 * @brief Constructor. Known buffer files of the directories are read (their
 * header only), files left by an interrupted merge are removed.
 *
 * @param config The directories and thresholds.
 * @param flush Flushes an RRD file in rrdcached (nothing with librrd), throws
 * on error.
 * @param io_context The pool on which merges run.
 * @param now The clock, replaced by the tests.
 */
retention_manager::retention_manager(
    const retention_config& config,
    std::function<void(const std::filesystem::path&)> flush,
    boost::asio::io_context& io_context,
    std::function<clock::time_point()> now)
    : _config{config},
      _flush{std::move(flush)},
      _io_context{io_context},
      _now{std::move(now)},
      _logger{log_v2::instance().get(log_v2::RRD)},
      _events{0},
      _buffer_count{0},
      _summary_pending{false},
      _job_posted{false},
      _memory{0},
      _next_generation{0},
      _busy{false},
      _stopping{false},
      _stopped{false},
      _merges{0},
      _merged_points{0},
      _merge_duration{0},
      _summary_merges{0},
      _summary_points{0},
      _summary_duration{0},
      _was_failing{false} {
  absl::MutexLock lck(_data_m);
  clock::time_point start = _now();
  _next_scan = start;
  _next_merge_summary = start + summary_interval;
  _load();
}

/**
 * @brief Destructor: stop() if it was not called.
 */
retention_manager::~retention_manager() noexcept {
  try {
    stop();
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(_logger, "RRD: error while stopping the retention: {}",
                        e.what());
  }
}

/**
 * @brief Path of the RRD file of a metric or a status.
 *
 * @param k The metric or status.
 *
 * @return <metrics_dir>/<metric_id>.rrd or <status_dir>/<index_id>.rrd.
 */
std::filesystem::path retention_manager::_rrd_path(const key& k) const {
  return (k.is_status ? _config.status_dir : _config.metrics_dir) /
         fmt::format("{}.rrd", k.id);
}

/**
 * @brief Path of the buffer file of a metric or a status, next to its RRD
 * file.
 *
 * @param k The metric or status.
 *
 * @return <metrics_dir>/<metric_id>.prot or <status_dir>/<index_id>.prot.
 */
std::filesystem::path retention_manager::_buffer_path(const key& k) const {
  return (k.is_status ? _config.status_dir : _config.metrics_dir) /
         fmt::format("{}.prot", k.id);
}

/**
 * @brief Tell how to recover the points of a lost buffer: they are also in
 * the data_bin table, a rebuild of their graph reads them from it.
 *
 * @param k The metric or status of the lost buffer.
 *
 * @return The end of the log message, naming the graph to rebuild.
 */
std::string retention_manager::_rebuild_hint(const key& k) {
  if (k.is_status)
    return fmt::format(
        "its points are lost from the graph, a rebuild of the graphs of index "
        "{} recovers them from the database",
        k.id);
  return fmt::format(
      "its points are lost from the graph, a rebuild of the graphs of the "
      "service of metric {} recovers them from the database",
      k.id);
}

/**
 * @brief Memory allocated for the points of a buffer: a vector keeps its
 * capacity, not its size.
 *
 * @param b The buffer.
 *
 * @return The size in bytes of its points in memory.
 */
size_t retention_manager::_capacity(const buffer& b) {
  return b.memory_points.capacity() * sizeof(retention_point);
}

/**
 * @brief Free the points in memory of a buffer. The vector is replaced, not
 * cleared: clear() keeps its capacity.
 *
 * @param b The buffer, left without points in memory.
 */
void retention_manager::_release_points(buffer& b) {
  _memory -= _capacity(b);
  std::vector<retention_point>().swap(b.memory_points);
}

/**
 * @brief Take the points in memory of a buffer without copying them: the
 * buffer is left with an empty vector and their memory leaves the count.
 *
 * @param b The buffer, left without points in memory.
 *
 * @return The points, in their arrival order.
 */
std::vector<retention_point> retention_manager::_take_points(buffer& b) {
  _memory -= _capacity(b);
  std::vector<retention_point> retval;
  retval.swap(b.memory_points);
  return retval;
}

/**
 * @brief Remove a buffer from memory and from the statistics. Its buffer file,
 * if any, is left to the caller.
 *
 * @param it The buffer.
 */
void retention_manager::_erase(absl::flat_hash_map<key, buffer>::iterator it) {
  _release_points(it->second);
  _memory -= buffer_overhead;
  _failing_keys.erase(it->first);
  _buffers.erase(it);
  // Release: a stream that reads 0 sees the end of the merge of this buffer.
  _buffer_count.fetch_sub(1, std::memory_order_release);
}

/**
 * @brief Read the interval and the number of points of a buffer file without
 * loading its points: the packed field of the values is skipped, its length
 * gives the number of points (8 bytes per metric value, 1 byte per state).
 *
 * @param path The buffer file.
 * @param is_status True for a status buffer.
 *
 * @return The interval of the metric (the last one present) and the number of
 * points, nothing if the content of the file is not a buffer file.
 * @throw msg_fmt if the file can't be opened or its size read.
 */
std::optional<retention_manager::buffer_header> retention_manager::read_header(
    const std::filesystem::path& path,
    bool is_status) {
  int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0)
    throw msg_fmt("RRD: cannot open retention buffer '{}': {}", path.string(),
                  std::strerror(errno));
  absl::Cleanup closer = [fd] { ::close(fd); };
  struct stat st;
  if (::fstat(fd, &st))
    throw msg_fmt("RRD: cannot read the size of retention buffer '{}': {}",
                  path.string(), std::strerror(errno));
  if (st.st_size > std::numeric_limits<int>::max())
    return std::nullopt;
  google::protobuf::io::FileInputStream file(fd);
  google::protobuf::io::CodedInputStream input(&file);
  // The file stream skips with lseek, which succeeds past the end of the
  // file: the limit makes a truncated field fail.
  input.PushLimit(static_cast<int>(st.st_size));

  const int values_field = is_status ? 4 : 5;
  const size_t value_size = is_status ? 1 : sizeof(double);
  buffer_header retval;
  for (;;) {
    uint32_t tag = input.ReadTag();
    if (tag == 0)
      return input.ConsumedEntireMessage() && file.GetErrno() == 0
                 ? std::optional<buffer_header>(retval)
                 : std::nullopt;
    int field = WireFormatLite::GetTagFieldNumber(tag);
    auto wire_type = WireFormatLite::GetTagWireType(tag);
    if (field == 1 && wire_type == WireFormatLite::WIRETYPE_VARINT) {
      if (!input.ReadVarint32(&retval.interval))
        return std::nullopt;
    } else if (field == values_field &&
               wire_type == WireFormatLite::WIRETYPE_LENGTH_DELIMITED) {
      uint32_t length;
      if (!input.ReadVarint32(&length) || length % value_size ||
          !input.Skip(length))
        return std::nullopt;
      retval.points += length / value_size;
    } else if (!WireFormatLite::SkipField(&input, tag))
      return std::nullopt;
  }
}

/**
 * @brief Find the buffer files of the directories: each one becomes a buffer
 * whose points are on disk. Files left by an interrupted merge are removed.
 */
void retention_manager::_load() {
  clock::time_point now = _now();
  for (bool is_status : {false, true}) {
    const std::filesystem::path& dir =
        is_status ? _config.status_dir : _config.metrics_dir;
    if (dir.empty() || (is_status && dir == _config.metrics_dir))
      continue;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec), end;
    if (ec)
      continue;
    for (; it != end; it.increment(ec)) {
      if (ec)
        break;
      const std::filesystem::path& path = it->path();
      std::string name = path.filename().string();
      if (absl::EndsWith(name, ".rrd.tmp") ||
          absl::EndsWith(name, ".rrd.to_merge")) {
        SPDLOG_LOGGER_INFO(_logger,
                           "RRD: removing '{}' left by an interrupted merge",
                           path.string());
        std::error_code rm_ec;
        std::filesystem::remove(path, rm_ec);
        continue;
      }
      if (!absl::EndsWith(name, ".prot"))
        continue;
      uint64_t id;
      if (!absl::SimpleAtoi(path.stem().string(), &id))
        continue;
      std::optional<buffer_header> header;
      try {
        header = read_header(path, is_status);
      } catch (const std::exception& e) {
        // The file is kept: it is found again at the next start.
        SPDLOG_LOGGER_ERROR(_logger, "{}, it is ignored until the next start",
                            e.what());
        continue;
      }
      if (!header) {
        std::error_code size_ec;
        auto size = std::filesystem::file_size(path, size_ec);
        SPDLOG_LOGGER_ERROR(_logger,
                            "RRD: retention buffer '{}' ({} bytes) is "
                            "unreadable, it is removed: {}",
                            path.string(), size_ec ? 0 : size,
                            _rebuild_hint({id, is_status}));
        std::filesystem::remove(path, size_ec);
        continue;
      }
      if (header->points == 0) {
        // Left empty by _remove_buffer_file(): nothing to merge.
        std::error_code rm_ec;
        std::filesystem::remove(path, rm_ec);
        continue;
      }
      buffer& b = _buffers[{id, is_status}];
      b.params.interval = header->interval;
      b.on_disk = true;
      b.disk_points = header->points;
      b.last_activity = now;
      b.generation = ++_next_generation;
      _memory += buffer_overhead;
    }
  }
  _buffer_count.store(_buffers.size(), std::memory_order_release);
  if (!_buffers.empty())
    SPDLOG_LOGGER_INFO(_logger, "RRD: {} retention buffers found on disk",
                       _buffers.size());
}

/**
 * @brief Tell where a point of a metric or status goes, from the last update
 * of its file known by its buffer.
 *
 * @param k The metric or status.
 * @param time The time of the point.
 *
 * @return write if the identifier has no buffer; otherwise
 * write_with_buffer if the last update is unknown or before time, buffer if it
 * is after time, duplicate if it is time.
 */
retention_manager::route_decision retention_manager::route(
    const key& k,
    uint64_t time) const {
  // The usual case: no late point, nothing to look up.
  if (!has_buffers())
    return route_decision::write;
  absl::ReaderMutexLock lck(_data_m);
  auto it = _buffers.find(k);
  if (it == _buffers.end())
    return route_decision::write;
  if (it->second.last_update == 0 || it->second.last_update < time)
    return route_decision::write_with_buffer;
  if (it->second.last_update == time)
    return route_decision::duplicate;
  return route_decision::buffer;
}

/**
 * @brief A point has been written in the file: the last update of the file is
 * its time. Called after a route() that answered write_with_buffer.
 *
 * @param k The metric or status.
 * @param time The time of the point.
 */
void retention_manager::set_last_update(const key& k, uint64_t time) {
  if (!has_buffers())
    return;
  absl::MutexLock lck(_data_m);
  auto it = _buffers.find(k);
  if (it != _buffers.end() && it->second.last_update < time)
    it->second.last_update = time;
}

/**
 * @brief Add a point to the buffer of a metric or status, created if needed.
 *
 * @param k The metric or status.
 * @param params The parameters of its RRD file.
 * @param p The point.
 * @param last_update The last update of the file given by RRD with its
 * refusal, 0 if unknown.
 * @param rebuilding True if the file is being rebuilt: the buffer is not
 * merged until take_rebuilt().
 */
void retention_manager::add(const key& k,
                            const file_params& params,
                            const retention_point& p,
                            uint64_t last_update,
                            bool rebuilding) {
  absl::MutexLock lck(_data_m);
  auto [it, created] = _buffers.try_emplace(k);
  buffer& b = it->second;
  if (created) {
    b.generation = ++_next_generation;
    _memory += buffer_overhead;
    _buffer_count.fetch_add(1, std::memory_order_relaxed);
  }
  if (params.interval) {
    b.params.interval = params.interval;
    b.params.rrd_len = params.rrd_len;
    b.params.value_type = params.value_type;
  }
  if (last_update > b.last_update)
    b.last_update = last_update;
  if (b.points() == 0) {
    b.episode_end = b.last_update;
    b.newest_time = 0;
  }
  if (p.time > b.newest_time)
    b.newest_time = p.time;
  if (rebuilding)
    b.rebuilding = true;

  size_t before = _capacity(b);
  b.memory_points.push_back(p);
  _memory += _capacity(b) - before;

  b.last_activity = _now();
  b.events_at_activity = _events;
  _spill_if_needed();
}

/**
 * @brief Remove the buffer file of a metric or status whose points are merged
 * or dropped. If the file can't be removed, it is emptied: left as it is, its
 * old points would be merged again, or come back in a graph rebuilt or
 * recreated, and at the next start.
 *
 * @param k The metric or status.
 */
void retention_manager::_remove_buffer_file(const key& k) const {
  std::filesystem::path path = _buffer_path(k);
  std::error_code ec;
  // false without error: the file was already missing.
  if (std::filesystem::remove(path, ec) || !ec)
    return;
  std::error_code resize_ec;
  std::filesystem::resize_file(path, 0, resize_ec);
  if (resize_ec)
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: cannot remove nor empty retention buffer '{}': "
                        "{}, its points will be merged again",
                        path.string(), ec.message());
  else
    SPDLOG_LOGGER_WARN(_logger,
                       "RRD: cannot remove retention buffer '{}', it is "
                       "emptied: {}",
                       path.string(), ec.message());
}

/**
 * @brief Remove the buffer of a metric or status and its file. The caller
 * holds a merge_guard on it.
 *
 * @param k The metric or status.
 */
void retention_manager::remove(const key& k) {
  absl::MutexLock lck(_data_m);
  auto it = _buffers.find(k);
  if (it != _buffers.end()) {
    if (it->second.on_disk)
      _remove_buffer_file(k);
    _erase(it);
  }
}

/**
 * @brief End of the rebuild of a metric or status: give the points received
 * during the rebuild, in their arrival order, and remove its buffer.
 *
 * @param k The metric or status rebuilt.
 *
 * @return The points set aside, read from memory and from the buffer file, and
 * the parameters of the file.
 */
retention_manager::rebuilt_points retention_manager::take_rebuilt(
    const key& k) {
  absl::MutexLock lck(_data_m);
  rebuilt_points retval;
  auto it = _buffers.find(k);
  if (it == _buffers.end())
    return retval;
  buffer& b = it->second;
  retval.params = b.params;
  if (b.on_disk) {
    if (std::optional<disk_buffer> disk = _read_disk(k))
      retval.points = std::move(disk->points);
    _remove_buffer_file(k);
  }
  std::vector<retention_point> memory = _take_points(b);
  if (retval.points.empty())
    retval.points = std::move(memory);
  else
    retval.points.insert(retval.points.end(), memory.begin(), memory.end());
  _erase(it);
  return retval;
}

/**
 * @brief Write buffers to disk when the memory limit is exceeded, the biggest
 * first, until the memory is under half the limit.
 *
 * The points written are not merged sooner: they will be at their size
 * threshold or at the end of their episode.
 */
void retention_manager::_spill_if_needed() {
  // The flat part of each buffer stays in memory when its points go to disk:
  // only the points count, otherwise a memory taken by many buffers would
  // trigger a sort and a write at each point without ever going down.
  auto points_memory = [this]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(_data_m) {
    return _memory - buffer_overhead * _buffers.size();
  };
  if (points_memory() <= _config.memory_limit)
    return;
  clock::time_point now = _now();
  if (now < _next_spill)
    return;
  std::vector<std::pair<size_t, key>> sizes;
  sizes.reserve(_buffers.size());
  for (auto& [k, b] : _buffers)
    if (!b.in_merge && !b.memory_points.empty())
      sizes.emplace_back(_capacity(b), k);
  absl::c_sort(sizes,
               [](const auto& a, const auto& b) { return a.first > b.first; });

  size_t written = 0;
  for (auto& [size, k] : sizes) {
    if (points_memory() <= _config.memory_limit / 2)
      break;
    if (!_write_to_disk(k, _buffers[k])) {
      _next_spill = now + std::chrono::seconds(60);
      break;
    }
    ++written;
  }
  SPDLOG_LOGGER_DEBUG(_logger,
                      "RRD: memory limit of the retention reached, {} buffers "
                      "written to disk, {} bytes left in memory",
                      written, _memory);
}

/**
 * @brief Move the points in memory of a buffer to its file: the primer goes
 * with them.
 *
 * @param k The metric or status of the buffer.
 * @param b The buffer.
 *
 * @return true on success; on failure the points stay in memory.
 */
bool retention_manager::_write_to_disk(const key& k, buffer& b) {
  if (!_append_to_disk(k, b.params, b.memory_points, b.primer))
    return false;
  b.on_disk = true;
  b.disk_points += b.memory_points.size();
  b.primer.reset();
  _release_points(b);
  return true;
}

/**
 * @brief Append points to the buffer file of a metric or status, as one
 * message. A failed write is undone by truncating the file to its previous
 * size.
 *
 * @param k The metric or status of the buffer.
 * @param params The parameters of its RRD file, saved with the points.
 * @param points The points to append.
 * @param primer The primer of a COUNTER or DERIVE, if any.
 *
 * @return true on success.
 */
bool retention_manager::_append_to_disk(
    const key& k,
    const file_params& params,
    const std::vector<retention_point>& points,
    const std::optional<retention_point>& primer) {
  std::string data;
  if (k.is_status) {
    StatusRetentionBatch batch;
    batch.set_interval(params.interval);
    batch.set_rrd_len(params.rrd_len);
    batch.mutable_times()->Reserve(points.size());
    batch.mutable_states()->Reserve(points.size());
    for (const retention_point& p : points) {
      batch.add_times(p.time);
      batch.add_states(static_cast<uint32_t>(p.value));
    }
    batch.SerializeToString(&data);
  } else {
    MetricRetentionBatch batch;
    batch.set_interval(params.interval);
    batch.set_rrd_len(params.rrd_len);
    batch.set_value_type(params.value_type);
    batch.mutable_times()->Reserve(points.size());
    batch.mutable_values()->Reserve(points.size());
    for (const retention_point& p : points) {
      batch.add_times(p.time);
      batch.add_values(p.value);
    }
    if (primer) {
      batch.set_primer_time(primer->time);
      batch.set_primer_value(primer->value);
    }
    batch.SerializeToString(&data);
  }

  std::filesystem::path path = _buffer_path(k);
  int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0640);
  if (fd < 0) {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: could not open retention buffer '{}': {}",
                        path.string(), strerror(errno));
    return false;
  }
  absl::Cleanup closer = [fd] { ::close(fd); };
  struct stat st;
  if (::fstat(fd, &st)) {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: could not stat retention buffer '{}': {}",
                        path.string(), strerror(errno));
    return false;
  }
  const char* buf = data.data();
  size_t left = data.size();
  while (left) {
    ssize_t n = ::write(fd, buf, left);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      SPDLOG_LOGGER_ERROR(_logger,
                          "RRD: could not write retention buffer '{}': {}",
                          path.string(), strerror(errno));
      if (::ftruncate(fd, st.st_size))
        SPDLOG_LOGGER_ERROR(_logger,
                            "RRD: could not truncate retention buffer '{}': {}",
                            path.string(), strerror(errno));
      return false;
    }
    buf += n;
    left -= n;
  }
  return true;
}

/**
 * @brief Read the points of the buffer file of a metric or status. A file
 * whose content can't be decoded is removed; a file that can't be opened is
 * kept, so that its points are read again at the next try.
 *
 * @param k The metric or status of the buffer.
 *
 * @return The content of the file, nothing if there is no file or if its
 * content can't be decoded.
 * @throw msg_fmt if the file exists but can't be opened or its size read.
 */
std::optional<retention_manager::disk_buffer> retention_manager::_read_disk(
    const key& k) {
  std::filesystem::path path = _buffer_path(k);
  std::error_code ec;
  auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    if (ec == std::errc::no_such_file_or_directory)
      return std::nullopt;
    throw msg_fmt("RRD: cannot read the size of retention buffer '{}': {}",
                  path.string(), ec.message());
  }
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw msg_fmt("RRD: cannot open retention buffer '{}': {}", path.string(),
                  std::strerror(errno));

  disk_buffer retval;
  bool ok = false;
  if (k.is_status) {
    StatusRetentionBatch batch;
    if (batch.ParseFromIstream(&in) &&
        batch.times_size() == batch.states_size()) {
      retval.params.interval = batch.interval();
      retval.params.rrd_len = batch.rrd_len();
      retval.points.reserve(batch.times_size());
      for (int i = 0; i < batch.times_size(); ++i)
        retval.points.push_back(
            {batch.times(i), static_cast<double>(batch.states(i))});
      ok = true;
    }
  } else {
    MetricRetentionBatch batch;
    if (batch.ParseFromIstream(&in) &&
        batch.times_size() == batch.values_size()) {
      retval.params.interval = batch.interval();
      retval.params.rrd_len = batch.rrd_len();
      retval.params.value_type =
          static_cast<Metric_ValueType>(batch.value_type());
      retval.points.reserve(batch.times_size());
      for (int i = 0; i < batch.times_size(); ++i)
        retval.points.push_back({batch.times(i), batch.values(i)});
      if (batch.has_primer_time() && batch.has_primer_value())
        retval.primer =
            retention_point{batch.primer_time(), batch.primer_value()};
      ok = true;
    }
  }
  if (!ok) {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: retention buffer '{}' ({} bytes) is unreadable, "
                        "it is removed: {}",
                        path.string(), size, _rebuild_hint(k));
    std::filesystem::remove(path, ec);
    return std::nullopt;
  }
  return retval;
}

/**
 * @brief Tell if a buffer can be merged now for the given criterion.
 *
 * @param b The buffer.
 * @param c The criterion.
 * @param now The current time.
 *
 * @return true if the buffer meets the criterion and may be merged now.
 */
bool retention_manager::_eligible(const buffer& b,
                                  criterion c,
                                  clock::time_point now) const {
  if (b.in_merge || b.rebuilding || b.points() == 0 || now < b.no_merge_before)
    return false;
  switch (c) {
    case criterion::orphan:
      return now - b.last_activity >=
             std::chrono::seconds(_config.orphan_interval);
    case criterion::size:
      // A buffer still growing waits for the end of its burst, unless it
      // never pauses (points more frequent than settle_delay).
      return b.points() >= _config.merge_samples_threshold &&
             (now - b.last_activity >= settle_delay ||
              b.points() >= 4 * _config.merge_samples_threshold);
    case criterion::complete: {
      uint32_t interval = effective_interval(b.params.interval);
      return b.episode_end && b.newest_time + interval >= b.episode_end &&
             now - b.last_activity >= settle_delay;
    }
    case criterion::activity: {
      // A silence counts only if the stream received other events since the
      // last point: otherwise the whole flow is paused, and the episode may
      // go on when it resumes.
      uint32_t interval = effective_interval(b.params.interval);
      return now - b.last_activity >=
                 std::chrono::seconds(interval * activity_threshold) &&
             _events > b.events_at_activity;
    }
  }
  return false;
}

/**
 * @brief Go through all the buffers and list the ones to merge, by criterion:
 * the orphans from the oldest, the biggest first, the complete episodes from
 * the oldest, then the finished episodes from the oldest in intervals.
 *
 * @param now The current time.
 */
void retention_manager::_scan(clock::time_point now) {
  _next_scan = now + scan_interval;
  std::vector<std::pair<clock::time_point, key>> orphans;
  std::vector<std::pair<size_t, key>> big;
  std::vector<std::pair<clock::time_point, key>> complete;
  std::vector<std::pair<clock::time_point, key>> finished;
  for (auto it = _buffers.begin(); it != _buffers.end();) {
    const key& k = it->first;
    buffer& b = it->second;
    // After a merge, a COUNTER or DERIVE buffer keeps its last point as the
    // primer of the next late points; once orphaned, the episode is over.
    if (b.points() == 0 && !b.in_merge && !b.rebuilding &&
        now - b.last_activity >=
            std::chrono::seconds(_config.orphan_interval)) {
      auto to_erase = it++;
      _erase(to_erase);
      continue;
    }
    if (_eligible(b, criterion::orphan, now))
      orphans.emplace_back(b.last_activity, k);
    else if (_eligible(b, criterion::size, now))
      big.emplace_back(b.points(), k);
    else if (_eligible(b, criterion::complete, now))
      complete.emplace_back(b.last_activity, k);
    else if (_eligible(b, criterion::activity, now)) {
      uint32_t interval = effective_interval(b.params.interval);
      finished.emplace_back(
          b.last_activity + std::chrono::seconds(interval * activity_threshold),
          k);
    }
    ++it;
  }
  absl::c_sort(orphans);
  absl::c_sort(big,
               [](const auto& a, const auto& b) { return a.first > b.first; });
  absl::c_sort(complete);
  absl::c_sort(finished);
  for (auto& o : orphans)
    _candidates.emplace_back(o.second, criterion::orphan);
  for (auto& o : big)
    _candidates.emplace_back(o.second, criterion::size);
  for (auto& o : complete)
    _candidates.emplace_back(o.second, criterion::complete);
  for (auto& o : finished)
    _candidates.emplace_back(o.second, criterion::activity);
}

/**
 * @brief Choose the next buffer to merge and take its points in memory. Each
 * candidate is checked again: it may have been removed or received a point
 * since the scan.
 *
 * @param now The current time.
 *
 * @return The job of the buffer to merge, or nothing if no candidate is left.
 */
std::optional<retention_manager::job> retention_manager::_next_job(
    clock::time_point now) {
  for (;;) {
    if (_candidates.empty()) {
      if (now < _next_scan)
        return std::nullopt;
      _scan(now);
      if (_candidates.empty())
        return std::nullopt;
    }
    auto [k, c] = _candidates.front();
    _candidates.pop_front();
    auto it = _buffers.find(k);
    if (it == _buffers.end() || !_eligible(it->second, c, now))
      continue;
    buffer& b = it->second;
    job j{k, b.generation, b.params, _take_points(b), b.primer, b.on_disk};
    b.primer.reset();
    b.in_merge = true;
    return j;
  }
}

/**
 * @brief Post the merge task on the pool and mark the manager busy, so that no
 * other task is posted before its end.
 */
void retention_manager::_post_job() {
  _set_busy(true);
  boost::asio::post(_io_context, [this] { _run_job(); });
}

/**
 * @brief Set _busy and its copy read without lock by evaluate().
 *
 * @param busy True while a job is posted or runs.
 */
void retention_manager::_set_busy(bool busy) {
  _busy = busy;
  _job_posted.store(busy, std::memory_order_relaxed);
}

/**
 * @brief Start a merge if one is due and none runs. Cheap: without lock while
 * no buffer exists or a job is posted, and it only scans the buffers every
 * scan_interval.
 */
void retention_manager::evaluate() {
  // Without buffer, nothing to merge nor to scan; only a summary still to
  // log needs a job.
  if (!has_buffers() && !_summary_pending.load(std::memory_order_relaxed))
    return;
  // A posted job posts the next one itself.
  if (_job_posted.load(std::memory_order_relaxed))
    return;
  absl::MutexLock lck(_data_m);
  if (_busy || _stopping)
    return;
  if (_candidates.empty() && _now() < _next_scan)
    return;
  _post_job();
}

/**
 * @brief Task of the pool: one merge, then the next one is posted. Only one
 * such task exists at a time (_busy).
 */
void retention_manager::_run_job() {
  std::optional<job> j;
  {
    absl::MutexLock lck(_data_m);
    if (_stopping) {
      _set_busy(false);
      return;
    }
    clock::time_point now = _now();
    _log_summaries(now);
    j = _next_job(now);
    if (!j) {
      _set_busy(false);
      return;
    }
  }
  try {
    _merge(*j);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: unexpected error in the retention merge of '{}': "
                        "{}",
                        _rrd_path(j->k).string(), e.what());
  }
  absl::MutexLock lck(_data_m);
  if (_stopping)
    _set_busy(false);
  else
    _post_job();
}

/**
 * @brief Merge a buffer into its RRD file, then update the buffer: emptied on
 * success, given its points back with a retry delay on failure.
 *
 * Writes to the file wait during the merge (merge_guard). If the buffer was
 * removed before the merge started, its points are dropped.
 *
 * @param j The job: the buffer and the points taken from memory.
 */
void retention_manager::_merge(job& j) {
  {
    absl::MutexLock lck(_merging_key_m);
    _merging_key = j.k;
  }
  // The merge_guards waiting for this file wake up at the unlock: absl::Mutex
  // evaluates their condition again.
  absl::Cleanup unlock = [this] {
    absl::MutexLock lck(_merging_key_m);
    _merging_key.reset();
  };

  bool alive;
  {
    absl::ReaderMutexLock lck(_data_m);
    auto it = _buffers.find(j.k);
    alive = it != _buffers.end() && it->second.generation == j.generation;
  }
  if (!alive)
    return;

  merge_request request;
  std::string error;
  merge_result result;
  // Points taken from memory: on failure, they go back to the buffer.
  const size_t memory_count = j.memory_points.size();
  auto start = clock::now();
  // The preparation is in the try too: an exception there (bad_alloc while
  // reading a big buffer file) must also give the buffer its points back and
  // clear in_merge, or the buffer would never be merged nor written again.
  try {
    request.rrd_path = _rrd_path(j.k);
    request.is_status = j.k.is_status;
    request.interval = j.params.interval;
    request.rrd_len = j.params.rrd_len;
    request.value_type = j.params.value_type;
    if (j.on_disk) {
      if (std::optional<disk_buffer> disk = _read_disk(j.k)) {
        request.points = std::move(disk->points);
        if (!j.primer)
          j.primer = disk->primer;
        // A buffer known by its header only has its interval, not the rest.
        if (!request.rrd_len) {
          request.interval = disk->params.interval;
          request.rrd_len = disk->params.rrd_len;
          request.value_type = disk->params.value_type;
        }
      }
    }
    // The points taken from memory end the request, which then holds them
    // alone: moved without buffer file, appended after the points of the
    // file and freed from j.memory_points with one. The failure branch takes
    // them back from j.memory_points if it still has them, else from the end
    // of the request.
    if (request.points.empty())
      request.points.swap(j.memory_points);
    else {
      request.points.insert(request.points.end(), j.memory_points.begin(),
                            j.memory_points.end());
      std::vector<retention_point>().swap(j.memory_points);
    }
    request.primer = j.primer;
    result = merge_into_rrd(request, _flush, _logger);
  } catch (const std::exception& e) {
    error = e.what();
  }
  auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
      clock::now() - start);

  absl::MutexLock lck(_data_m);
  auto it = _buffers.find(j.k);
  if (it == _buffers.end() || it->second.generation != j.generation)
    return;
  buffer& b = it->second;
  b.in_merge = false;
  if (error.empty()) {
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: {} points merged into '{}' in {} ms",
                        result.merged_points, request.rrd_path.string(),
                        duration.count() / 1000.0);
    ++_merges;
    ++_summary_merges;
    _summary_pending.store(true, std::memory_order_relaxed);
    _merged_points += result.merged_points;
    _summary_points += result.merged_points;
    _merge_duration += duration;
    _summary_duration += duration;
    b.failure_count = 0;
    b.no_merge_before = clock::time_point();
    b.last_error.clear();
    _failing_keys.erase(j.k);
    if (j.on_disk) {
      _remove_buffer_file(j.k);
      b.on_disk = false;
      b.disk_points = 0;
    }
    if (!j.k.is_status && result.last_point &&
        (request.value_type == Metric_ValueType_COUNTER ||
         request.value_type == Metric_ValueType_DERIVE) &&
        !b.primer)
      b.primer = result.last_point;
    if (b.points() == 0 && !b.primer && !b.rebuilding)
      _erase(it);
  } else {
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: merge into '{}' failed: {}",
                        request.rrd_path.string(), error);
    // Only the points taken from memory go back, before those received during
    // the merge; the points of the buffer file are still in it. They are in
    // j.memory_points, unless they were given to the request: then they are
    // its last memory_count points (merge_into_rrd does not change it).
    if (memory_count) {
      std::vector<retention_point> taken;
      if (!j.memory_points.empty())
        taken = std::move(j.memory_points);
      else if (request.points.size() == memory_count)
        taken = std::move(request.points);
      else
        taken.assign(request.points.end() - memory_count, request.points.end());
      size_t before = _capacity(b);
      if (b.memory_points.empty())
        b.memory_points = std::move(taken);
      else
        b.memory_points.insert(b.memory_points.begin(), taken.begin(),
                               taken.end());
      _memory += _capacity(b) - before;
    }
    if (!b.primer)
      b.primer = j.primer;
    // Written now rather than at the next spill or stop: a crash of cbd
    // before the next merge would lose them. If the write fails too (a full
    // disk, often the cause of the merge failure), they stay in memory.
    if (!b.memory_points.empty())
      _write_to_disk(j.k, b);
    ++b.failure_count;
    auto delay =
        retry_delay * (1 << std::min<uint32_t>(b.failure_count - 1, 5));
    if (delay > max_retry_delay)
      delay = max_retry_delay;
    b.no_merge_before = _now() + delay;
    b.last_error = error;
    _failing_keys.insert(j.k);
    _last_failure = fmt::format("{}: {}", request.rrd_path.string(), error);
  }
}

/**
 * @brief Log the summaries, each at most once per summary_interval (10 min):
 * merges done (INFO), buffers that can't be merged (ERROR), end of the
 * failures.
 *
 * @param now The current time.
 */
void retention_manager::_log_summaries(clock::time_point now) {
  if (now >= _next_merge_summary) {
    if (_summary_merges)
      SPDLOG_LOGGER_INFO(
          _logger,
          "RRD: {} retention merges done ({} points, {} ms on average), {} "
          "buffers waiting",
          _summary_merges, _summary_points,
          _summary_duration.count() / 1000.0 / _summary_merges,
          _buffers.size());
    _summary_merges = 0;
    _summary_points = 0;
    _summary_duration = std::chrono::microseconds(0);
    _next_merge_summary = now + summary_interval;
  }
  if (!_failing_keys.empty()) {
    if (now >= _next_failure_summary) {
      std::vector<std::string> examples;
      for (const key& k : _failing_keys) {
        examples.push_back(_rrd_path(k).string());
        if (examples.size() == 10)
          break;
      }
      SPDLOG_LOGGER_ERROR(_logger,
                          "RRD: {} retention buffers can't be merged into "
                          "their RRD file ({}), last error: {}",
                          _failing_keys.size(), fmt::join(examples, ", "),
                          _last_failure);
      _next_failure_summary = now + summary_interval;
      _was_failing = true;
    }
  } else if (_was_failing) {
    SPDLOG_LOGGER_INFO(_logger,
                       "RRD: all the retention buffers can be merged again");
    _was_failing = false;
    _next_failure_summary = clock::time_point();
  }
  _summary_pending.store(_summary_merges != 0 || _was_failing,
                         std::memory_order_relaxed);
}

/**
 * @brief Stop the merges, waiting for the end of the running one, then write
 * every buffer in memory to its file. A buffer that only contains a primer is
 * not written.
 */
void retention_manager::stop() {
  absl::MutexLock lck(_data_m);
  if (_stopped)
    return;
  _stopping = true;
  _data_m.Await(absl::Condition(this, &retention_manager::_not_busy));
  size_t written = 0;
  size_t lost_buffers = 0;
  size_t lost_points = 0;
  for (auto& [k, b] : _buffers) {
    if (b.memory_points.empty())
      continue;
    if (_write_to_disk(k, b)) {
      ++written;
    } else {
      ++lost_buffers;
      lost_points += b.memory_points.size();
    }
  }
  _stopped = true;
  if (written)
    SPDLOG_LOGGER_INFO(_logger, "RRD: {} retention buffers written to disk",
                       written);
  if (lost_buffers)
    SPDLOG_LOGGER_ERROR(
        _logger,
        "RRD: {} retention buffers ({} points) could not be written to disk, "
        "their points are lost from the graphs: a rebuild of these graphs "
        "recovers them from the database",
        lost_buffers, lost_points);
}

/**
 * @brief Statistics of the retention, added to those of the RRD stream.
 *
 * @param tree The statistics of the stream, completed.
 */
void retention_manager::statistics(nlohmann::json& tree) const {
  absl::ReaderMutexLock lck(_data_m);
  tree["retention_buffers"] = _buffers.size();
  tree["retention_memory"] = _memory;
  tree["retention_merges"] = _merges;
  tree["retention_merged_points"] = _merged_points;
  tree["retention_merge_average_ms"] =
      _merges ? _merge_duration.count() / 1000.0 / _merges : 0.0;
  tree["retention_failing_buffers"] = _failing_keys.size();
}

/**
 * @brief For the tests: number of points of a buffer, in memory and on disk.
 *
 * @param k The metric or status.
 *
 * @return The number of points, 0 without buffer.
 */
size_t retention_manager::buffer_points(const key& k) const {
  absl::ReaderMutexLock lck(_data_m);
  auto it = _buffers.find(k);
  return it == _buffers.end() ? 0 : it->second.points();
}

/**
 * @brief For the tests: memory accounted for the buffers.
 *
 * @return The memory in bytes.
 */
uint64_t retention_manager::memory() const {
  absl::ReaderMutexLock lck(_data_m);
  return _memory;
}

/**
 * @brief For the tests: tell if no merge task is posted or running.
 *
 * @return true if no merge task is posted or running.
 */
bool retention_manager::idle() const {
  absl::ReaderMutexLock lck(_data_m);
  return !_busy;
}

}  // namespace com::centreon::broker::rrd
