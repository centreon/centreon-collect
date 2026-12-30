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

#include "com/centreon/broker/stats_exporter/stream.hh"

#include "com/centreon/broker/exceptions/shutdown.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/stats_exporter/metrics_builder.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;

/* The heartbeats are saved at most this often while the stream runs, and at
 * stop. The start or stop of a poller is saved at once. */
static constexpr std::chrono::seconds k_save_interval(300);

/**
 * @brief Construct the stream; start() arms its timer.
 *
 * @param conf endpoint configuration
 * @param registry poller registry of the endpoint
 * @param source what is read from Broker at each export
 * @param exporter where requests are sent
 * @param io_context context of the export timer
 * @param logger
 * @param start_time Broker time of the start of Broker
 */
stream::stream(const exporter_config::pointer& conf,
               const poller_registry::pointer& registry,
               const std::shared_ptr<broker_source>& source,
               const std::shared_ptr<otlp::exporter_base>& exporter,
               const std::shared_ptr<asio::io_context>& io_context,
               const std::shared_ptr<spdlog::logger>& logger,
               time_t start_time)
    : io::stream("stats_exporter"),
      _conf(conf),
      _registry(registry),
      _source(source),
      _exporter(exporter),
      _logger(logger),
      _start_time(start_time),
      _timer(*io_context) {}

/**
 * @brief Arm the export timer. The stream must be owned by a shared_ptr.
 */
void stream::start() {
  absl::MutexLock l(_protect);
  _schedule();
}

/**
 * @brief Arm the timer for the next export, unless the stream is stopped.
 */
void stream::_schedule() {
  if (_stopped)
    return;
  _timer.expires_after(std::chrono::seconds(_conf->export_interval));
  _timer.async_wait(
      [me = weak_from_this()](const boost::system::error_code& ec) {
        if (auto self = me.lock())
          self->_on_timer(ec);
      });
}

/**
 * @brief Export, save the registry if it is time, and arm the next export.
 * Runs on the asio pool: no exception leaves it.
 *
 * @param ec operation_aborted when the timer is cancelled by stop()
 */
void stream::_on_timer(const boost::system::error_code& ec) {
  if (ec)
    return;
  {
    absl::MutexLock l(_protect);
    /* The timer may have expired just before stop() cancelled it. */
    if (_stopped)
      return;
    _ticking = true;
  }
  try {
    export_now();
    _registry->save(k_save_interval);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(_logger, "stats_exporter: export failed: {}", e.what());
  } catch (...) {
    SPDLOG_LOGGER_ERROR(_logger,
                        "stats_exporter: export failed: unknown exception");
  }
  absl::MutexLock l(_protect);
  _ticking = false;
  _schedule();
}

/**
 * @brief Condition of stop(): no export tick is running.
 */
bool stream::_tick_ended() const {
  return !_ticking;
}

/**
 * @brief Condition of stop(): no tick is running and no Export call is
 * pending.
 */
bool stream::_export_ended() const {
  return !_ticking && !_inflight;
}

/**
 * @brief Gather a snapshot of Broker and of the pollers and send it, unless
 * the previous export is still in flight.
 *
 * The exporter is called without the lock held: its completion callback
 * takes it and may run before export_async returns.
 *
 * @return true if a request was sent
 */
bool stream::export_now() {
  broker_snapshot s;
  {
    absl::MutexLock l(_protect);
    if (_stopped)
      return false;
    if (_inflight) {
      ++_exports_skipped;
      SPDLOG_LOGGER_WARN(_logger,
                         "stats_exporter: previous export still in flight, "
                         "export skipped");
      return false;
    }
    _inflight = true;
    s.export_failures = _export_failures;
  }

  /* Until export_async has taken the callback, nothing else clears _inflight:
   * an exception here would skip every later export. */
  try {
    uint64_t nb_points = 0;
    s.now = std::time(nullptr);
    s.start_time = _start_time;
    s.identity = _source->identity();
    s.pool_size = _source->pool_size();
    _source->stats(&s.processing, &s.sql);
    s.endpoints = _source->endpoints();
    /* Another Broker of this server (central and central-rrd) is not a
     * poller: it never sends heartbeats, so it would show as a stale one, and
     * the events it sends are not those of a poller. */
    auto same_server = [&s](const std::string& type, uint64_t poller_id) {
      return type == "broker" && poller_id == s.identity.poller_id;
    };
    for (endpoint_view& e : s.endpoints)
      for (client_view& c : e.clients)
        if (same_server(c.type, c.poller_id))
          c.poller_id = 0;
    std::vector<peer_view> peers = _source->peers();
    peers.erase(std::remove_if(peers.begin(), peers.end(),
                               [&same_server](const peer_view& p) {
                                 return same_server(p.type, p.poller_id);
                               }),
                peers.end());
    _registry->observe_peers(peers, s.now);
    s.pollers =
        _registry->snapshot(s.now, _conf->stale_after, _conf->forget_after);
    otlp::exporter_base::ExportRequest request =
        metrics_builder::build(s, &nb_points);

    SPDLOG_LOGGER_DEBUG(_logger,
                        "stats_exporter: exporting {} datapoints, {} pollers",
                        nb_points, s.pollers.pollers.size());
    _exporter->export_async(
        std::move(request), nb_points,
        [me = weak_from_this()](const ::grpc::Status& status,
                                const otlp::exporter_base::ExportResponse&,
                                uint64_t) {
          if (auto self = me.lock())
            self->_on_exported(status);
        });
  } catch (...) {
    absl::MutexLock l(_protect);
    _inflight = false;
    throw;
  }
  return true;
}

/**
 * @brief Count the result of an export and allow the next one.
 *
 * @param status gRPC status of the Export call
 */
void stream::_on_exported(const ::grpc::Status& status) {
  absl::MutexLock l(_protect);
  _inflight = false;
  if (status.ok())
    ++_exports_sent;
  else
    ++_export_failures[status.error_code()];
}

/**
 * @brief This stream is write-only.
 *
 * @param d reset
 * @param deadline unused
 * @throw exceptions::shutdown always
 */
bool stream::read(std::shared_ptr<io::data>& d,
                  time_t deadline [[maybe_unused]]) {
  d.reset();
  throw exceptions::shutdown("cannot read from stats_exporter stream");
}

/**
 * @brief Feed the poller registry with an Instance or InstanceStatus event.
 *
 * @param d event
 * @return 1: the event is stored in the registry
 */
int stream::write(const std::shared_ptr<io::data>& d) {
  if (!validate(d, get_name()))
    return 1;

  const time_t now = std::time(nullptr);
  switch (d->type()) {
    case neb::pb_instance::static_type():
      if (_registry->on_instance(
              std::static_pointer_cast<neb::pb_instance>(d)->obj(), now))
        _save_registry();
      break;
    case neb::pb_instance_status::static_type():
      _registry->on_instance_status(
          std::static_pointer_cast<neb::pb_instance_status>(d)->obj(), now);
      break;
    default:
      break;
  }
  return 1;
}

/**
 * @brief Nothing is buffered: every event is acknowledged by write().
 *
 * @return 0
 */
int stream::flush() {
  return 0;
}

/**
 * @brief Cancel the export timer, end the export in flight and save the poller
 * registry.
 *
 * Once the streams are stopped, cbd deletes the singletons the source reads
 * and unloads the module: a tick or an Export callback still running then
 * would use them or run unloaded code. So stop() waits for the running tick,
 * cancels the call it may have sent, and waits for the call to end, at most
 * export_timeout seconds in all.
 *
 * @return 0: every event was acknowledged by write()
 */
int32_t stream::stop() {
  const absl::Time deadline =
      absl::Now() + absl::Seconds(_conf->export_timeout);
  {
    absl::MutexLock l(_protect);
    _stopped = true;
    _timer.cancel();
    _protect.AwaitWithDeadline(absl::Condition(this, &stream::_tick_ended),
                               deadline);
  }
  /* Without the lock: the exporter may complete a call on this thread. */
  _exporter->cancel_exports();
  {
    absl::MutexLock l(_protect);
    if (!_protect.AwaitWithDeadline(
            absl::Condition(this, &stream::_export_ended), deadline))
      SPDLOG_LOGGER_WARN(_logger,
                         "stats_exporter: export still running {} s after the "
                         "stop, not awaited",
                         _conf->export_timeout);
  }
  _save_registry();
  return 0;
}

/**
 * @brief Save the registry now, if it changed. A failure is logged only: the
 * pollers stay in memory and the next save writes them.
 */
void stream::_save_registry() noexcept {
  try {
    _registry->save();
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(_logger, "stats_exporter: cannot save the pollers: {}",
                        e.what());
  }
}

/**
 * @brief Counters of the stream, for the stats module and the gRPC API.
 *
 * @param tree where they are added
 */
void stream::statistics(nlohmann::json& tree) const {
  absl::MutexLock l(_protect);
  tree["exports_sent"] = _exports_sent;
  tree["exports_skipped"] = _exports_skipped;
  uint64_t failures = 0;
  for (const auto& [code, count] : _export_failures)
    failures += count;
  tree["export_failures"] = failures;
  tree["export_inflight"] = _inflight;
  tree["pollers_known"] = _registry->size();
}
