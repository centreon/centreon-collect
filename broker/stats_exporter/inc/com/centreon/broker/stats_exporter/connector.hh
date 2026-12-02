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

#ifndef CCB_STATS_EXPORTER_CONNECTOR_HH
#define CCB_STATS_EXPORTER_CONNECTOR_HH

#include "com/centreon/broker/io/endpoint.hh"
#include "com/centreon/broker/stats_exporter/exporter_config.hh"
#include "com/centreon/broker/stats_exporter/poller_registry.hh"

namespace com::centreon::broker::stats_exporter {

/**
 * @brief Endpoint of a stats_exporter output. It owns the poller registry,
 * so that the registry survives a reopening of the stream, and saves it in
 * the persistent cache of the endpoint.
 */
class connector : public io::endpoint {
  const exporter_config::pointer _conf;
  const time_t _start_time;
  const std::string _cache_file;
  poller_registry::pointer _registry;

 public:
  explicit connector(const exporter_config::pointer& conf,
                     std::shared_ptr<persistent_cache> cache = nullptr);
  ~connector() noexcept override;
  connector(const connector&) = delete;
  connector& operator=(const connector&) = delete;

  std::shared_ptr<io::stream> open() override;
};

}  // namespace com::centreon::broker::stats_exporter

#endif  // !CCB_STATS_EXPORTER_CONNECTOR_HH
