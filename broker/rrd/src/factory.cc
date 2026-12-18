/**
 * Copyright 2011-2022, 2026 Centreon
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

#include "com/centreon/broker/rrd/factory.hh"

#include "com/centreon/broker/rrd/connector.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/log_v2/log_v2.hh"

using namespace com::centreon::exceptions;
using namespace com::centreon::broker;
using namespace com::centreon::broker::rrd;
using com::centreon::common::log_v2::log_v2;

namespace {

/**
 *  Search for a property value.
 *
 *  @param[in] cfg  Configuration object.
 *  @param[in] key  Key to get.
 *  @param[in] thrw Should throw if value is not found.
 *  @param[in] def  Default value.
 *
 *  @return The value, or def if the key is missing and thrw is false.
 *  @throw msg_fmt if the key is missing and thrw is true.
 */
std::string _find_param(config::endpoint const& cfg,
                        const std::string& key,
                        bool thrw = true,
                        const std::string& def = "") {
  auto it = cfg.params.find(key);
  if (cfg.params.end() == it) {
    if (thrw)
      throw msg_fmt(
          "RRD: no '{}' defined "
          " for endpoint '{}'",
          key, cfg.name);
    else
      return def;
  }
  return it->second;
}

}  // namespace

/**
 *  Check if a configuration match the RRD layer.
 *
 *  @param[in] cfg  Endpoint configuration.
 *
 *  @return True if the configuration matches the RRD layer.
 */
bool factory::has_endpoint(const config::endpoint& cfg,
                           io::extension* ext) const {
  if (ext)
    *ext = io::extension("RRD", false, false);
  return cfg.type == "rrd";
}

/**
 *  Build a RRD endpoint from a configuration.
 *
 *  @param[in]  cfg         Endpoint configuration.
 *  @param[out] is_acceptor Will be set to false.
 *  @param[in]  cache       Unused.
 *
 *  @return Endpoint matching the given configuration.
 *  @throw msg_fmt naming the endpoint if a path is missing or a value is not
 *  valid (port, cache_size, retention keys).
 */
io::endpoint* factory::new_endpoint(
    config::endpoint& cfg,
    const std::map<std::string, std::string>& global_params [[maybe_unused]],
    bool& is_acceptor,
    std::shared_ptr<persistent_cache> cache [[maybe_unused]]) const {
  if (cfg.params.find("ignore_update_errors") != cfg.params.end())
    SPDLOG_LOGGER_WARN(log_v2::instance().get(log_v2::RRD),
                       "RRD: 'ignore_update_errors' of endpoint '{}' is no "
                       "longer used, it can be removed",
                       cfg.name);

  // Local socket path.
  std::string path{_find_param(cfg, "path", false)};

  // Network connection.
  uint32_t port = 0;
  if (!absl::SimpleAtoi(_find_param(cfg, "port", false, "0"), &port)) {
    throw msg_fmt("RRD: bad port defined for endpoint '{}'", cfg.name);
  }

  // Get rrd creator cache size.
  uint32_t cache_size = 16;
  {
    auto it = cfg.params.find("cache_size");
    if (it != cfg.params.end() && !absl::SimpleAtoi(it->second, &cache_size)) {
      throw msg_fmt("RRD: bad port defined for endpoint '{}'", cfg.name);
    }
  }

  // Should metrics be written ?
  bool write_metrics;
  {
    std::map<std::string, std::string>::const_iterator it(
        cfg.params.find("write_metrics"));
    if (it != cfg.params.end()) {
      if (!absl::SimpleAtob(it->second, &write_metrics)) {
        log_v2::instance()
            .get(log_v2::CORE)
            ->error(
                "factory: cannot parse the 'write_metrics' boolean: the "
                "content is '{}'",
                it->second);
        write_metrics = true;
      }
    } else
      write_metrics = true;
  }

  // Should status be written ?
  bool write_status;
  {
    auto it = cfg.params.find("write_status");
    if (it != cfg.params.end()) {
      if (!absl::SimpleAtob(it->second, &write_status)) {
        log_v2::instance()
            .get(log_v2::CORE)
            ->error(
                "factory: cannot parse the 'write_status' boolean: the content "
                "is '{}'",
                it->second);
        write_status = true;
      }
    } else
      write_status = true;
  }

  // Get metrics RRD path.
  std::string metrics_path{write_metrics ? _find_param(cfg, "metrics_path")
                                         : ""};

  // Get status RRD path.
  std::string status_path{write_status ? _find_param(cfg, "status_path") : ""};

  // Thresholds of the retention of the points older than their RRD file.
  retention_config retention;
  auto read_threshold = [&cfg](const char* key, auto* value) {
    auto it = cfg.params.find(key);
    if (it != cfg.params.end() &&
        (!absl::SimpleAtoi(it->second, value) || *value == 0))
      throw msg_fmt("RRD: bad '{}' value '{}' for endpoint '{}'", key,
                    it->second, cfg.name);
  };
  read_threshold("retention_buffer_orphan_interval",
                 &retention.orphan_interval);
  read_threshold("retention_merge_samples_threshold",
                 &retention.merge_samples_threshold);
  read_threshold("retention_buffer_memory_limit", &retention.memory_limit);
  // Below, the buffers would go to disk almost at each point.
  constexpr uint64_t min_memory_limit = 1024 * 1024;
  if (retention.memory_limit < min_memory_limit)
    throw msg_fmt(
        "RRD: 'retention_buffer_memory_limit' of endpoint '{}' must be at "
        "least {} bytes, not {}",
        cfg.name, min_memory_limit, retention.memory_limit);

  // Create endpoint.
  std::unique_ptr<rrd::connector> endp{std::make_unique<rrd::connector>()};
  if (write_metrics)
    endp->set_metrics_path(metrics_path);
  if (write_status)
    endp->set_status_path(status_path);
  if (!path.empty())
    endp->set_cached_local(path);
  else if (port)
    endp->set_cached_net(port);
  endp->set_cache_size(cache_size);
  endp->set_write_metrics(write_metrics);
  endp->set_write_status(write_status);
  endp->set_retention(retention);
  is_acceptor = false;
  return endp.release();
}
