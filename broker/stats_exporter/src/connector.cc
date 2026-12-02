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

#include "com/centreon/broker/stats_exporter/connector.hh"

#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/otlp/otlp_exporter.hh"
#include "com/centreon/broker/persistent_cache.hh"
#include "com/centreon/broker/stats_exporter/broker_source.hh"
#include "com/centreon/broker/stats_exporter/stream.hh"
#include "com/centreon/common/pool.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;
using log_v2 = com::centreon::common::log_v2::log_v2;

/* The stream only needs the events that describe the pollers. */
static constexpr multiplexing::muxer_filter _stats_exporter_filter = {
    neb::pb_instance::static_type(), neb::pb_instance_status::static_type()};

/* Reversing the mandatory filter makes the applier force exactly this set and
 * ignore any user "filters" block. */
static constexpr multiplexing::muxer_filter _stats_exporter_forbidden_filter =
    multiplexing::muxer_filter(_stats_exporter_filter).reverse();

/**
 * @brief Construct the endpoint and load the pollers saved in its cache.
 *
 * @param conf endpoint configuration
 * @param cache persistent cache of the endpoint, may be null
 */
connector::connector(const exporter_config::pointer& conf,
                     std::shared_ptr<persistent_cache> cache)
    : io::endpoint(false,
                   _stats_exporter_filter,
                   _stats_exporter_forbidden_filter),
      _conf(conf),
      _start_time(std::time(nullptr)),
      _cache_file(cache ? cache->get_cache_file() : std::string()) {
  auto logger = log_v2::instance().get(log_v2::STATS);
  _registry =
      std::make_shared<poller_registry>(_start_time, std::move(cache), logger);
  try {
    size_t loaded = _registry->load();
    if (!_cache_file.empty())
      SPDLOG_LOGGER_INFO(logger, "stats_exporter: {} pollers loaded from {}",
                         loaded, _cache_file);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(logger, "stats_exporter: fail to read cache {}: {}",
                        _cache_file, e.what());
  }
}

/**
 * @brief Save the pollers. The streams are already stopped by the failover.
 */
connector::~connector() noexcept {
  auto logger = log_v2::instance().get(log_v2::STATS);
  try {
    if (_registry->save())
      SPDLOG_LOGGER_INFO(logger, "stats_exporter: {} pollers saved to {}",
                         _registry->size(), _cache_file);
  } catch (const std::exception& e) {
    SPDLOG_LOGGER_ERROR(logger, "stats_exporter: fail to save cache {}: {}",
                        _cache_file, e.what());
  }
}

/**
 * @brief Create the output stream, with its own gRPC exporter, and arm its
 * export timer.
 *
 * @return the new stream
 */
std::shared_ptr<io::stream> connector::open() {
  auto logger = log_v2::instance().get(log_v2::STATS);
  auto s = std::make_shared<stream>(
      _conf, _registry, std::make_shared<live_source>(),
      std::make_shared<otlp::otlp_exporter>(_conf->grpc, _conf->export_timeout,
                                            logger, "stats_exporter"),
      com::centreon::common::pool::io_context_ptr(), logger, _start_time);
  s->start();
  return s;
}
