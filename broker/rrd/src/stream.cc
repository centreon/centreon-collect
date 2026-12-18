/**
 * Copyright 2011-2015,2017, 2020-2026 Centreon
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

#include "com/centreon/broker/rrd/stream.hh"

#include "com/centreon/broker/exceptions/shutdown.hh"
#include "com/centreon/broker/rrd/exceptions/open.hh"
#include "com/centreon/broker/rrd/exceptions/update.hh"
#include "com/centreon/broker/rrd/internal.hh"

#include "bbdo/storage/metric.hh"
#include "bbdo/storage/remove_graph.hh"
#include "bbdo/storage/status.hh"

#include "com/centreon/common/pool.hh"

#include <iterator>

#include <absl/container/btree_set.h>
#include <absl/strings/str_join.h>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <fmt/std.h>

namespace com::centreon::broker::rrd {

namespace {

/**
 * @brief Return the keys of a map, in its iteration order.
 *
 * @tparam map_type The type of the map.
 * @param data The map whose keys are extracted.
 *
 * @return A vector of the keys.
 */
template <class map_type>
std::vector<typename map_type::key_type> _keys_of_map(const map_type& data) {
  std::vector<typename map_type::key_type> ret;
  ret.reserve(data.size());
  for (const auto& key_val : data) {
    ret.push_back(key_val.first);
  }
  return ret;
}

/**
 * @brief Return the values of a map, sorted and without duplicates.
 *
 * @tparam map_type The type of the map.
 * @param data The map whose values are extracted.
 *
 * @return A set of the values.
 */
template <class map_type>
absl::btree_set<typename map_type::mapped_type> _values_of_map(
    const map_type& data) {
  absl::btree_set<typename map_type::mapped_type> ret;
  for (const auto& key_val : data) {
    ret.insert(key_val.second);
  }
  return ret;
}

/**
 * @brief The retention of a stream: its merges run on the shared pool and
 * flush the files through the backend of the stream.
 *
 * @param cfg The retention configuration of the endpoint.
 * @param backend The backend of the stream, which flushes a file before its
 * merge.
 *
 * @return The retention manager.
 */
template <typename T>
std::unique_ptr<retention_manager> _make_retention(const retention_config& cfg,
                                                   T& backend) {
  return std::make_unique<retention_manager>(
      cfg,
      [&backend](const std::filesystem::path& path) {
        backend.flush(path.string());
      },
      common::pool::io_context());
}

}  // namespace

/**
 * @brief Members common to the three backends; the retention is created by
 * the public constructors, once the backend is connected.
 *
 * @param metrics_path The directory of the metric RRD files.
 * @param status_path The directory of the status RRD files.
 * @param backend_path The directory given to the backend.
 * @param cache_size The number of RRD file templates kept by the backend.
 * @param write_metrics Whether metrics are written.
 * @param write_status Whether statuses are written.
 */
template <typename T>
stream<T>::stream(std::filesystem::path metrics_path,
                  std::filesystem::path status_path,
                  const std::filesystem::path& backend_path,
                  uint32_t cache_size,
                  bool write_metrics,
                  bool write_status)
    : io::stream("RRD"),
      _metrics_path(std::move(metrics_path)),
      _status_path(std::move(status_path)),
      _write_metrics(write_metrics),
      _write_status(write_status),
      _backend(backend_path, cache_size),
      _logger{log_v2::instance().get(log_v2::RRD)},
      _metrics_prefix{(_metrics_path / "").string()},
      _status_prefix{(_status_path / "").string()} {}

/**
 *  Standard constructor.
 *
 *  @param[in] metrics_path         Path in which metrics RRD files
 *                                  should be written.
 *  @param[in] status_path          Path in which status RRD files
 *                                  should be written.
 *  @param[in] cache_size           The maximum number of cache element.
 *  @param[in] retention_cfg        Thresholds of the retention of the points
 *                                  older than their RRD file.
 *  @param[in] write_metrics        Set to true if metrics graph must be
 *                                  written.
 *  @param[in] write_status         Set to true if status graph must be
 *                                  written.
 */
template <>
stream<lib>::stream(std::filesystem::path metrics_path,
                    std::filesystem::path status_path,
                    uint32_t cache_size,
                    const retention_config& retention_cfg,
                    bool write_metrics,
                    bool write_status)
    : stream(metrics_path,
             status_path,
             !metrics_path.empty() ? metrics_path : status_path,
             cache_size,
             write_metrics,
             write_status) {
  _retention = _make_retention(retention_cfg, _backend);
}

/**
 *  Local socket constructor.
 *
 *  @param[in] local  Local socket connection parameters.
 *  Other parameters: see standard constructor.
 */
template <>
stream<cached<asio::local::stream_protocol::socket>>::stream(
    std::filesystem::path metrics_path,
    std::filesystem::path status_path,
    uint32_t cache_size,
    const std::string& local,
    const retention_config& retention_cfg,
    bool write_metrics,
    bool write_status)
    : stream(metrics_path,
             status_path,
             metrics_path,
             cache_size,
             write_metrics,
             write_status) {
  _backend.connect_local(local);
  _retention = _make_retention(retention_cfg, _backend);
}

/**
 *  Network socket constructor.
 *
 *  @param[in] port  rrdcached listening port.
 *  Other parameters: see standard constructor.
 */
template <>
stream<cached<asio::ip::tcp::socket>>::stream(
    std::filesystem::path metrics_path,
    std::filesystem::path status_path,
    uint32_t cache_size,
    unsigned short port,
    const retention_config& retention_cfg,
    bool write_metrics,
    bool write_status)
    : stream(metrics_path,
             status_path,
             metrics_path,
             cache_size,
             write_metrics,
             write_status) {
  _backend.connect_remote("localhost", port);
  _retention = _make_retention(retention_cfg, _backend);
}

/**
 *  Read data.
 *
 *  @param[out] d         Cleared.
 *  @param[in]  deadline  Timeout.
 *
 *  @return This method throws.
 */
template <typename T>
bool stream<T>::read(std::shared_ptr<io::data>& d, time_t deadline) {
  (void)deadline;
  d.reset();
  throw com::centreon::broker::exceptions::shutdown(
      "cannot read from RRD stream");
}

/**
 *  Update backend after a sigup.
 */
template <typename T>
void stream<T>::update() {
  _backend.clean();
}

/**
 * @brief Path of the RRD file of a metric or a status.
 *
 * @param k The metric or status.
 *
 * @return <metrics_path>/<metric_id>.rrd or <status_path>/<index_id>.rrd,
 * valid until the next call.
 */
template <typename T>
const std::string& stream<T>::_path(const retention_manager::key& k) {
  _path_buffer.clear();
  fmt::format_to(std::back_inserter(_path_buffer), "{}{}.rrd",
                 k.is_status ? _status_prefix : _metrics_prefix, k.id);
  return _path_buffer;
}

/**
 * @brief Write a point of a metric or a status in its RRD file, created if
 * needed, or in the retention.
 *
 * - The retention knows the last update L of the file after a refusal: a
 *   point before L goes to the buffer of the metric without a write attempt,
 *   a point at L is a duplicate.
 * - Otherwise the point is written. If RRD refuses it, L is in the refusal: a
 *   point at L is a duplicate, logged as an ERROR: Engine should never send
 *   the same point twice. A point before L is a late point: a WARNING, once
 *   per episode since the next ones are buffered without a write attempt,
 *   then the point goes to the buffer, to be merged into the file later.
 *
 * Writes wait for the end of a merge of the same file.
 *
 * @param k The metric or status.
 * @param params The parameters to create its RRD file.
 * @param p The point (the Engine state for a status).
 */
template <typename T>
void stream<T>::_write_point(const retention_manager::key& k,
                             const retention_manager::file_params& params,
                             const retention_point& p) {
  const std::string& path = _path(k);
  // Engine should never send the same point twice.
  auto log_duplicate = [&] {
    SPDLOG_LOGGER_ERROR(_logger,
                        "RRD: ignored update error in file '{}': time {} is "
                        "the last update time of the file",
                        path, p.time);
  };
  /* A merge only runs on an identifier with a buffer, and only this stream
   * creates buffers: without buffer, no merge of this file runs nor can start
   * during this write. A merge that ended renamed the file before removing the
   * buffer, under _data_m, which route() takes. */
  retention_manager::route_decision decision = _retention->route(k, p.time);
  std::optional<retention_manager::merge_guard> lock;
  if (decision != retention_manager::route_decision::write) {
    lock.emplace(_retention.get(), k);
    // The merge waited for may have changed or removed the buffer.
    decision = _retention->route(k, p.time);
  }
  switch (decision) {
    case retention_manager::route_decision::duplicate:
      log_duplicate();
      return;
    case retention_manager::route_decision::buffer:
      SPDLOG_LOGGER_DEBUG(_logger, "RRD: late point at {} for '{}' buffered",
                          p.time, path);
      _retention->add(k, params, p, 0);
      return;
    case retention_manager::route_decision::write:
    case retention_manager::route_decision::write_with_buffer:
      break;
  }

  try {
    _backend.open(path);
  } catch (const exceptions::open&) {
    _backend.open(path, params.rrd_len, p.time - 1, params.interval,
                  params.value_type);
  }
  std::string value = rrd_value(p.value, params.value_type, k.is_status);
  SPDLOG_LOGGER_TRACE(_logger, "RRD: update '{}' with {}:{}", path, p.time,
                      value);
  update_result result = _backend.update(p.time, value);
  switch (result.outcome) {
    case update_outcome::written:
      if (decision == retention_manager::route_decision::write_with_buffer)
        _retention->set_last_update(k, p.time);
      return;
    case update_outcome::failed:
      return;
    case update_outcome::refused:
      break;
  }
  if (result.last_update == static_cast<time_t>(p.time)) {
    log_duplicate();
    return;
  }
  if (result.last_update)
    SPDLOG_LOGGER_WARN(_logger,
                       "RRD: late point at {} for '{}', older than its last "
                       "update {}: buffered for merge",
                       p.time, path, result.last_update);
  else
    SPDLOG_LOGGER_WARN(_logger,
                       "RRD: late point at {} for '{}', the last update of the "
                       "file can't be read in the refusal: buffered for merge",
                       p.time, path);
  _retention->add(k, params, p, result.last_update);
}

/**
 * @brief Handle a metric point: route it to its RRD file (see _write_point()),
 * or set it aside until the end of the rebuild of this file.
 *
 * Without interval, the metric is taken as checked every 60 seconds.
 *
 * @param m The metric point.
 */
template <typename T>
void stream<T>::_process_metric(const Metric& m) {
  SPDLOG_LOGGER_DEBUG(_logger, "RRD: new pb data for metric {} (time {})",
                      m.metric_id(), m.time());
  retention_manager::key k{m.metric_id(), false};
  retention_manager::file_params params{
      effective_interval(static_cast<uint32_t>(m.interval())),
      static_cast<uint32_t>(m.rrd_len()), m.value_type()};
  retention_point p{m.time(), m.value()};
  if (_metrics_last_rebuilt.contains(m.metric_id())) {
    SPDLOG_LOGGER_DEBUG(_logger,
                        "RRD: metric {} is being rebuilt, data at {} postponed",
                        m.metric_id(), m.time());
    _retention->add(k, params, p, 0, true);
  } else
    _write_point(k, params, p);
}

/**
 * @brief Handle a status point: route it to its RRD file (see _write_point()),
 * or set it aside until the end of the rebuild of this file.
 *
 * The point keeps the Engine state, an unknown state being stored as 3; the
 * value written to the file (100, 75, 0 or unknown) is computed at write time.
 * Without interval, the service is taken as checked every 60 seconds.
 *
 * @param s The status point.
 */
template <typename T>
void stream<T>::_process_status(const Status& s) {
  SPDLOG_LOGGER_DEBUG(_logger,
                      "RRD: new pb status data for index {} (state {})",
                      s.index_id(), s.state());
  retention_manager::key k{s.index_id(), true};
  retention_manager::file_params params{effective_interval(s.interval()),
                                        s.rrd_len(), Metric_ValueType_GAUGE};
  // An unknown state is kept as 3, so that each state takes one byte in the
  // buffer files.
  retention_point p{s.time(), static_cast<double>(std::min<uint32_t>(
                                  static_cast<uint32_t>(s.state()), 3))};
  if (_status_last_rebuilt.contains(s.index_id())) {
    SPDLOG_LOGGER_DEBUG(_logger,
                        "RRD: status {} is being rebuilt, data at {} postponed",
                        s.index_id(), s.time());
    _retention->add(k, params, p, 0, true);
  } else
    _write_point(k, params, p);
}

/**
 * @brief Remove the RRD file of a metric or status and, unless asked to keep
 * it, its retention, after the end of its merge if one runs.
 *
 * @param k The metric or status.
 * @param keep_retention True to keep the retention buffer, as a metric
 * already rebuilt does at a new start of its rebuild.
 */
template <typename T>
void stream<T>::_remove(const retention_manager::key& k, bool keep_retention) {
  retention_manager::merge_guard lock(_retention.get(), k);
  if (!keep_retention)
    _retention->remove(k);
  _backend.remove(_path(k));
}

/**
 * @brief End of the rebuild of a metric or status: the points received during
 * the rebuild are written again. A point at the last time written by the
 * rebuild is already in the file and dropped; an older one goes to the
 * retention like any late point, since data_bin may not contain it.
 *
 * @param k The metric or status rebuilt.
 * @param last_rebuilt The last time written by the rebuild, 0 if none.
 */
template <typename T>
void stream<T>::_end_rebuild(const retention_manager::key& k,
                             uint64_t last_rebuilt) {
  retention_manager::rebuilt_points postponed = _retention->take_rebuilt(k);
  for (const retention_point& p : postponed.points) {
    if (p.time == last_rebuilt) {
      SPDLOG_LOGGER_DEBUG(_logger,
                          "RRD: postponed data at {} of '{}' already written "
                          "by the rebuild, ignored",
                          p.time, _path(k));
      continue;
    }
    _write_point(k, postponed.params, p);
  }
}

/**
 *  Write an event.
 *
 *  Points are written by _write_point(). Events of a metric or status being
 *  rebuilt are kept in the retention until the end of the rebuild. After each
 *  event, the retention may start a merge.
 *
 *  @param[in] d Data to write.
 *
 *  @return Number of events acknowledged.
 */
template <typename T>
int stream<T>::write(std::shared_ptr<io::data> const& d) {
  SPDLOG_LOGGER_TRACE(_logger, "RRD: stream::write.");
  _retention->event_received();
  switch (d->type()) {
    case storage::metric::static_type():
      if (_write_metrics) {
        Metric m;
        std::static_pointer_cast<storage::metric>(d)->convert_to_pb(m);
        _process_metric(m);
      }
      break;
    case storage::pb_metric::static_type():
      if (_write_metrics)
        _process_metric(std::static_pointer_cast<storage::pb_metric>(d)->obj());
      break;
    case storage::status::static_type():
      if (_write_status) {
        Status s;
        std::static_pointer_cast<storage::status>(d)->convert_to_pb(s);
        _process_status(s);
      }
      break;
    case storage::pb_status::static_type():
      if (_write_status)
        _process_status(std::static_pointer_cast<storage::pb_status>(d)->obj());
      break;
    case storage::pb_rebuild_message::static_type():
      SPDLOG_LOGGER_DEBUG(_logger, "RRD: RebuildMessage received");
      _rebuild(std::static_pointer_cast<storage::pb_rebuild_message>(d)->obj());
      break;
    case storage::pb_remove_graph_message::static_type():
      SPDLOG_LOGGER_DEBUG(_logger, "RRD: RemoveGraphsMessage received");
      _remove_graphs(
          std::static_pointer_cast<storage::pb_remove_graph_message>(d)->obj());
      break;
    case storage::remove_graph::static_type(): {
      SPDLOG_LOGGER_INFO(_logger, "storage::remove_graph");
      std::shared_ptr<storage::remove_graph> e(
          std::static_pointer_cast<storage::remove_graph>(d));
      SPDLOG_LOGGER_DEBUG(_logger, "RRD: remove graph request for {} {}",
                          e->is_index ? "index" : "metric", e->id);
      (e->is_index ? _status_last_rebuilt : _metrics_last_rebuilt).erase(e->id);
      _remove({e->id, e->is_index});
    } break;
    default:
      SPDLOG_LOGGER_WARN(
          _logger, "RRD: unknown BBDO message received of type {}", d->type());
  }

  _retention->evaluate();
  return 1;
}

/**
 * @brief Called by the failover when its queue is empty, and at least once a
 * second when nothing comes: the retention may start a merge, so that buffers
 * are merged without traffic.
 *
 * @return 0, write() acknowledges every event.
 */
template <typename T>
int stream<T>::flush() {
  _retention->evaluate();
  return 0;
}

/**
 * @brief Stop the merges and write the buffers to disk.
 *
 * @return 0, write() acknowledges every event.
 */
template <typename T>
int32_t stream<T>::stop() {
  _retention->stop();
  return 0;
}

/**
 * @brief Statistics of the stream: those of its retention.
 *
 * @param tree The statistics of the stream, completed.
 */
template <typename T>
void stream<T>::statistics(nlohmann::json& tree) const {
  _retention->statistics(tree);
}

/**
 * @brief Handle a rebuild message: its state says whether the rebuild starts,
 * brings data or ends.
 *
 * @param rm The rebuild message.
 */
template <typename T>
void stream<T>::_rebuild(const RebuildMessage& rm) {
  switch (rm.state()) {
    case RebuildMessage_State_START:
      _rebuild_start(rm);
      break;
    case RebuildMessage_State_DATA:
      if (_metrics_last_rebuilt.empty())
        SPDLOG_LOGGER_ERROR(_logger, "RRD: rebuild empty metric list");
      else {
        SPDLOG_LOGGER_DEBUG(_logger, "RRD: Data to rebuild metrics");
        _rebuild_data(rm);
      }
      break;
    case RebuildMessage_State_END:
      _rebuild_end(rm);
      break;
    default:
      SPDLOG_LOGGER_ERROR(
          _logger,
          "RRD: Bad 'state' value in rebuild message: it can only contain "
          "START, DATA or END");
      break;
  }
}

/**
 * @brief Start of a rebuild: the files of the metrics and statuses and their
 * retention are removed, and their next points are postponed until the end of
 * the rebuild. A metric already rebuilt keeps the points postponed since its
 * first start.
 *
 * @param rm The START message, with the metrics and their index.
 */
template <typename T>
void stream<T>::_rebuild_start(const RebuildMessage& rm) {
  if (rm.metric_to_index_id().empty()) {
    SPDLOG_LOGGER_ERROR(_logger, "RRD: rebuild empty metric list");
    return;
  }
  SPDLOG_LOGGER_INFO(_logger,
                     "RRD: Starting to rebuild metrics ({}) status ({})",
                     fmt::join(_keys_of_map(rm.metric_to_index_id()), ","),
                     fmt::join(_values_of_map(rm.metric_to_index_id()), ","));
  _metrics_to_index_rebuild.reserve(rm.metric_to_index_id().size());
  for (auto& [metric_id, index_id] : rm.metric_to_index_id()) {
    // A metric already rebuilt keeps the points postponed since its first
    // start: they are acknowledged. Only its file goes.
    bool rebuilding = _metrics_last_rebuilt.contains(metric_id);
    _metrics_last_rebuilt[metric_id] = 0;
    _remove({metric_id, false}, /*keep_retention=*/rebuilding);
    if (!_status_last_rebuilt.contains(index_id)) {
      _status_last_rebuilt[index_id] = 0;
      _metrics_to_index_rebuild[metric_id] = index_id;
      _remove({index_id, true});
    }
  }
}

/**
 * @brief End of a rebuild: the points postponed during the rebuild are
 * written (see _end_rebuild()).
 *
 * @param rm The END message, with the metrics and their index.
 */
template <typename T>
void stream<T>::_rebuild_end(const RebuildMessage& rm) {
  if (rm.metric_to_index_id().empty()) {
    SPDLOG_LOGGER_ERROR(_logger, "RRD: rebuild empty metric list");
    return;
  }
  SPDLOG_LOGGER_INFO(_logger,
                     "RRD: Finishing to rebuild metrics ({}) status ({})",
                     fmt::join(_keys_of_map(rm.metric_to_index_id()), ","),
                     fmt::join(_values_of_map(rm.metric_to_index_id()), ","));
  for (auto& [metric_id, index_id] : rm.metric_to_index_id()) {
    auto it = _metrics_last_rebuilt.find(metric_id);
    if (it != _metrics_last_rebuilt.end()) {
      uint64_t last_rebuilt = it->second;
      _metrics_last_rebuilt.erase(it);
      _end_rebuild({metric_id, false}, last_rebuilt);
    }
    it = _status_last_rebuilt.find(index_id);
    if (it != _status_last_rebuilt.end()) {
      uint64_t last_rebuilt = it->second;
      _status_last_rebuilt.erase(it);
      _end_rebuild({index_id, true}, last_rebuilt);
    }
    _metrics_to_index_rebuild.erase(metric_id);
  }
}

/**
 * @brief Remove the files of metrics and statuses. A removed file is no
 * longer rebuilt: otherwise its next points would go to a postponed buffer
 * that no end of rebuild would take.
 *
 * @param rgm The message, with the metrics and the indexes to remove.
 */
template <typename T>
void stream<T>::_remove_graphs(const RemoveGraphMessage& rgm) {
  for (uint64_t m : rgm.metric_ids()) {
    SPDLOG_LOGGER_INFO(_logger, "RRD: removing {} file", _path({m, false}));
    _metrics_last_rebuilt.erase(m);
    _remove({m, false});
  }
  for (uint64_t i : rgm.index_ids()) {
    SPDLOG_LOGGER_INFO(_logger, "RRD: removing {} file", _path({i, true}));
    _status_last_rebuilt.erase(i);
    _remove({i, true});
  }
}

/**
 * @brief Internal function called to read the protobuf RebuildMessage
 * when timeseries are received. It is here that RRD files are rebuilt.
 *
 * @tparam T The backend RRD.
 * @param rm The message to handle.
 */
template <typename T>
void stream<T>::_rebuild_data(const RebuildMessage& rm) {
  // we can receive the same status indexed by index_id in several metrics, so
  // whe have to reorder that in this container
  struct status_data {
    uint32_t check_interval = 60;
    uint32_t rrd_retention = 0;
    /// Engine state by time, an unknown state stored as 3 as in a direct
    /// write: without a U in the file, RRD would spread the previous state
    /// over the unknown period.
    absl::btree_map<uint64_t /*time*/, uint32_t /*state*/> time_to_state;
  };
  using index_id_to_status_values =
      absl::flat_hash_map<uint64_t /*index_id*/, status_data>;

  index_id_to_status_values status_values;

  auto fill_status_request = [&](uint64_t index_id, uint32_t check_interval,
                                 uint32_t rrd_retention,
                                 const com::centreon::broker::Point& pt) {
    if (!index_id)
      return;
    status_data& to_update = status_values[index_id];
    if (to_update.check_interval < check_interval)
      to_update.check_interval = check_interval;
    if (to_update.rrd_retention < rrd_retention)
      to_update.rrd_retention = rrd_retention;
    to_update.time_to_state[pt.ctime()] =
        std::min<uint32_t>(static_cast<uint32_t>(pt.status()), 3);
  };

  for (auto& p : rm.timeserie()) {
    std::deque<std::string> query;
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: Rebuilding metric {}", p.first);
    const std::string& path = _path({p.first, false});
    auto index_id_search = _metrics_to_index_rebuild.find(p.first);
    uint64_t index_id = 0;
    if (index_id_search != _metrics_to_index_rebuild.end()) {
      index_id = index_id_search->second;
    }

    int32_t data_source_type = p.second.data_source_type();
    if (data_source_type >= Metric_ValueType_GAUGE &&
        data_source_type <= Metric_ValueType_ABSOLUTE) {
      auto value_type = static_cast<Metric_ValueType>(data_source_type);
      for (auto& pt : p.second.pts()) {
        query.emplace_back(fmt::format(
            "{}:{}", pt.ctime(), rrd_value(pt.value(), value_type, false)));
        fill_status_request(index_id, p.second.check_interval(),
                            p.second.rrd_retention(), pt);
      }
    } else
      SPDLOG_LOGGER_DEBUG(_logger, "data_source_type = {} is not managed",
                          data_source_type);

    uint32_t interval = effective_interval(p.second.check_interval());
    if (!query.empty()) {
      time_t start_time;
      // we substract interval to ensure that first value will be accepted by
      // rrd
      if (!p.second.pts().empty())
        start_time = p.second.pts()[0].ctime() - interval;
      else
        start_time = std::time(nullptr) - interval;
      SPDLOG_LOGGER_TRACE(_logger, "'{}' start date set to {}", path,
                          start_time);
      try {
        /* Here, the file is opened only if it exists. */
        _backend.open(path);
      } catch (const exceptions::open& b) {
        /* Here, the file is created. */
        _backend.open(
            path, p.second.rrd_retention(), start_time, interval,
            static_cast<Metric_ValueType>(p.second.data_source_type()), true);
      }
      SPDLOG_LOGGER_TRACE(_logger, "{} points added to file '{}'", query.size(),
                          path);
      _backend.update(query);

      auto rebuild_it = _metrics_last_rebuilt.find(p.first);
      if (rebuild_it != _metrics_last_rebuilt.end()) {
        for (auto& pt : p.second.pts()) {
          if (static_cast<uint64_t>(pt.ctime()) > rebuild_it->second)
            rebuild_it->second = pt.ctime();
        }
      }

    } else
      SPDLOG_LOGGER_TRACE(_logger, "Nothing to rebuild in '{}'", path);
  }

  for (const auto& by_index_status_values : status_values) {
    SPDLOG_LOGGER_DEBUG(_logger, "RRD: Rebuilding status {}",
                        by_index_status_values.first);
    const std::string& status_path =
        _path({by_index_status_values.first, true});

    time_t start_time =
        by_index_status_values.second.time_to_state.begin()->first -
        by_index_status_values.second.check_interval;
    try {
      /* Here, the file is opened only if it exists. */
      _backend.open(status_path);
      SPDLOG_LOGGER_TRACE(_logger, "open '{}' start date set to {}",
                          status_path, start_time);
    } catch (const exceptions::open& b) {
      /* Here, the file is created. */
      _backend.open(status_path, by_index_status_values.second.rrd_retention,
                    start_time, by_index_status_values.second.check_interval,
                    Metric_ValueType_GAUGE, true);
      SPDLOG_LOGGER_TRACE(_logger,
                          "create '{}' start date set to {} retention set to "
                          "{}, check interval set to {}",
                          status_path, start_time,
                          by_index_status_values.second.rrd_retention,
                          by_index_status_values.second.check_interval);
    }
    SPDLOG_LOGGER_TRACE(_logger, "{} points added to file '{}'",
                        by_index_status_values.second.time_to_state.size(),
                        status_path);

    std::deque<std::string> status_query;
    for (const auto& [time, state] :
         by_index_status_values.second.time_to_state)
      status_query.emplace_back(fmt::format(
          "{}:{}", time, rrd_value(state, Metric_ValueType_GAUGE, true)));

    _backend.update(status_query);

    auto rebuild_it = _status_last_rebuilt.find(by_index_status_values.first);
    if (rebuild_it != _status_last_rebuilt.end()) {
      uint64_t last_time =
          by_index_status_values.second.time_to_state.rbegin()->first;
      if (last_time > rebuild_it->second)
        rebuild_it->second = last_time;
    }
  }
}

template class stream<lib>;
template class stream<cached<asio::local::stream_protocol::socket>>;
template class stream<cached<asio::ip::tcp::socket>>;

}  // namespace com::centreon::broker::rrd
