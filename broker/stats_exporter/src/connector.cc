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
 * @brief Construct the endpoint and its empty poller registry.
 *
 * @param conf endpoint configuration
 */
connector::connector(const exporter_config::pointer& conf)
    : io::endpoint(false,
                   _stats_exporter_filter,
                   _stats_exporter_forbidden_filter),
      _conf(conf),
      _start_time(std::time(nullptr)) {
  _registry = std::make_shared<poller_registry>(
      _start_time, log_v2::instance().get(log_v2::STATS));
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
