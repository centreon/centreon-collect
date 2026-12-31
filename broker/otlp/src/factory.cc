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

#include "com/centreon/broker/otlp/factory.hh"

#include "com/centreon/broker/cache/global_cache.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/config/endpoint_params.hh"
#include "com/centreon/broker/otlp/connector.hh"
#include "com/centreon/broker/otlp/endpoint_params.hh"
#include "com/centreon/common/pool.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::config::params;
using namespace com::centreon::broker::otlp;
using namespace com::centreon::broker::otlp::params;
using com::centreon::exceptions::msg_fmt;
using log_v2 = com::centreon::common::log_v2::log_v2;

static constexpr std::string_view k_module = "otlp";

/**
 * @brief Tell whether an endpoint configuration is an OTLP output.
 *
 * @param cfg endpoint configuration
 * @param ext if not null, set to the OTLP extension
 * @return true if the type is "otlp" (case-insensitive)
 */
bool factory::has_endpoint(const config::endpoint& cfg,
                           io::extension* ext) const {
  if (ext)
    *ext = io::extension("OTLP", false, false);
  return absl::EqualsIgnoreCase(cfg.type, "otlp");
}

/**
 * @brief Build the configuration of an OTLP endpoint from its parameters and
 * their default values.
 *
 * @param cfg endpoint configuration
 * @return the parsed configuration
 * @throw msg_fmt if endpoint is missing, a value is malformed, or
 * max_datapoints_per_batch or max_inflight_requests is 0
 */
otlp_config::pointer factory::parse_config(const config::endpoint& cfg) {
  auto conf = std::make_shared<otlp_config>();

  conf->grpc = parse_grpc_config(cfg, k_module);

  conf->max_datapoints_per_batch =
      get_uint(cfg, "max_datapoints_per_batch", 5000, k_module);
  conf->max_send_interval = get_uint(cfg, "max_send_interval", 10, k_module);
  conf->max_inflight_requests =
      get_uint(cfg, "max_inflight_requests", 4, k_module);
  conf->export_timeout = get_uint(cfg, "export_timeout", 30, k_module);

  conf->mapping_file = get_string(cfg, "mapping_file", "");

  // On default
  conf->send_thresholds = get_bool(cfg, "send_thresholds", true, k_module);
  conf->send_status = get_bool(cfg, "send_status", true, k_module);
  conf->send_min_max = get_bool(cfg, "send_min_max", true, k_module);

  conf->host_ip_exclude_link_local =
      get_bool(cfg, "host_ip_exclude_link_local", false, k_module);

  if (conf->max_datapoints_per_batch == 0)
    throw msg_fmt("otlp: 'max_datapoints_per_batch' must be > 0 for '{}'",
                  cfg.name);
  if (conf->max_inflight_requests == 0)
    throw msg_fmt("otlp: 'max_inflight_requests' must be > 0 for '{}'",
                  cfg.name);

  return conf;
}

/**
 * @brief Enable the persistent cache of the endpoint, whatever the "cache"
 * setting: the connector keeps the CMA host information in it.
 *
 * @param cfg endpoint configuration
 */
void factory::set_default_values(config::endpoint& cfg) const {
  cfg.cache_enabled = true;
}

/**
 * @brief Create the connector of an OTLP output.
 *
 * The global cache is loaded first when the applier state is loaded, because
 * host names are resolved from it.
 *
 * @param cfg endpoint configuration
 * @param global_params unused
 * @param is_acceptor set to false: an OTLP output is always a connector
 * @param cache persistent cache of the endpoint, it keeps the CMA host
 * information across restarts
 * @return the new connector
 * @throw msg_fmt if the configuration is invalid or the mapping file can't be
 * loaded
 */
io::endpoint* factory::new_endpoint(
    config::endpoint& cfg,
    const std::map<std::string, std::string>& global_params [[maybe_unused]],
    bool& is_acceptor,
    std::shared_ptr<persistent_cache> cache) const {
  is_acceptor = false;

  auto conf = parse_config(cfg);

  /* host.name resolution needs the persistent cache. Guarded because the
   * applier state is not loaded under unit tests. */
  if (config::applier::state::loaded())
    cache::global_cache::load(
        com::centreon::common::pool::io_context_ptr(),
        config::applier::state::instance().cache_dir() + ".cache.global");

  SPDLOG_LOGGER_INFO(log_v2::instance().get(log_v2::OTL),
                     "otlp: endpoint '{}' exporting to {}", cfg.name,
                     conf->grpc->get_hostport());

  return new connector(conf, std::move(cache));
}
