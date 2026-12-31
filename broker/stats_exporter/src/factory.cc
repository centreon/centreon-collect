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

#include "com/centreon/broker/stats_exporter/factory.hh"

#include "com/centreon/broker/config/endpoint_params.hh"
#include "com/centreon/broker/otlp/endpoint_params.hh"
#include "com/centreon/broker/stats_exporter/connector.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::config::params;
using namespace com::centreon::broker::stats_exporter;
using namespace com::centreon::broker::otlp::params;
using com::centreon::exceptions::msg_fmt;
using log_v2 = com::centreon::common::log_v2::log_v2;

static constexpr std::string_view k_module = "stats_exporter";

/**
 * @brief Tell whether an endpoint configuration is a stats_exporter output.
 *
 * @param cfg endpoint configuration
 * @param ext if not null, set to the STATS_EXPORTER extension
 * @return true if the type is "stats_exporter" (case-insensitive)
 */
bool factory::has_endpoint(const config::endpoint& cfg,
                           io::extension* ext) const {
  if (ext)
    *ext = io::extension("STATS_EXPORTER", false, false);
  return absl::EqualsIgnoreCase(cfg.type, "stats_exporter");
}

/**
 * @brief Build the configuration of a stats_exporter endpoint from its
 * parameters and their default values.
 *
 * @param cfg endpoint configuration
 * @return the parsed configuration
 * @throw msg_fmt if endpoint is missing, a value is malformed, a TLS file
 * cannot be read, or export_interval, export_timeout or stale_after is 0
 */
exporter_config::pointer factory::parse_config(const config::endpoint& cfg) {
  auto conf = std::make_shared<exporter_config>();
  conf->grpc = parse_grpc_config(cfg, k_module);
  conf->export_interval =
      get_uint(cfg, "export_interval", conf->export_interval, k_module);
  conf->export_timeout =
      get_uint(cfg, "export_timeout", conf->export_timeout, k_module);
  conf->stale_after = get_uint(cfg, "stale_after", conf->stale_after, k_module);
  conf->forget_after =
      get_uint(cfg, "forget_after", conf->forget_after, k_module);

  for (const auto& [key, value] :
       std::array<std::pair<std::string_view, uint32_t>, 3>{
           {{"export_interval", conf->export_interval},
            {"export_timeout", conf->export_timeout},
            {"stale_after", conf->stale_after}}})
    if (value == 0)
      throw msg_fmt("{}: '{}' must be > 0 for endpoint '{}'", k_module, key,
                    cfg.name);
  return conf;
}

/**
 * @brief Enable the persistent cache of the endpoint, whatever the "cache"
 * setting: the connector keeps the known pollers in it.
 *
 * @param cfg endpoint configuration
 */
void factory::set_default_values(config::endpoint& cfg) const {
  cfg.cache_enabled = true;
}

/**
 * @brief Create the connector of a stats_exporter output.
 *
 * @param cfg endpoint configuration
 * @param global_params unused
 * @param is_acceptor set to false: a stats_exporter output is a connector
 * @param cache persistent cache of the endpoint, it keeps the known pollers
 * across restarts
 * @return the new connector
 * @throw msg_fmt if the configuration is invalid
 */
io::endpoint* factory::new_endpoint(
    config::endpoint& cfg,
    const std::map<std::string, std::string>& global_params [[maybe_unused]],
    bool& is_acceptor,
    std::shared_ptr<persistent_cache> cache) const {
  is_acceptor = false;
  auto conf = parse_config(cfg);
  SPDLOG_LOGGER_INFO(log_v2::instance().get(log_v2::STATS),
                     "stats_exporter: endpoint '{}' exporting to {} every {} s",
                     cfg.name, conf->grpc->get_hostport(),
                     conf->export_interval);
  return new connector(conf, std::move(cache));
}
