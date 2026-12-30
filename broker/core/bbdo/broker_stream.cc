/**
 * Copyright 2026 Centreon
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 */

#include "broker/core/bbdo/broker_stream.hh"

#include "broker/core/bbdo/internal.hh"
#include "com/centreon/common/file_system.hh"

namespace com::centreon::broker::bbdo {

/**
 * @brief Construct a new broker_stream object
 *
 * @param state The applier state of cbd.
 * @param is_input true if we receive bbdo events such as broker input
 * @param grpc_serialized true if serialization is done by grpc stream only
 * @param extensions The extensions we can negotiate.
 */
broker_stream::broker_stream(
    config::applier::broker_state& state,
    bool is_input,
    bool grpc_serialized,
    const std::list<std::shared_ptr<io::extension>>& extensions)
    : stream(state, is_input, grpc_serialized, extensions),
      _broker_state{state} {}

/**
 * @brief The extended negotiation is supported when we have access to the php
 * cache configuration directory.
 *
 * @return true if it is supported, false otherwise.
 */
bool broker_stream::_supports_extended_negotiation() const {
  return !_broker_state.config_cache_dir().empty();
}

/**
 * @brief Handle a BBDO event. The Engine configuration version sent by a poller
 * is handled here, all the other events are common to cbd and cbmod.
 *
 * @param d The event to handle.
 */
void broker_stream::_handle_bbdo_event(const std::shared_ptr<io::data>& d) {
  switch (d->type()) {
    case pb_engine_configuration::static_type(): {
      const EngineConfiguration& ec =
          std::static_pointer_cast<pb_engine_configuration>(d)->obj();
      if (_peer_type == common::ENGINE) {
        SPDLOG_LOGGER_INFO(
            _logger,
            "BBDO: received engine configuration from Engine peer '{}'",
            ec.broker_name());
        bool match = check_poller_configuration(ec.poller_id(),
                                                ec.engine_config_version());
        auto engine_conf = std::make_shared<pb_engine_configuration>();
        auto& obj = engine_conf->mut_obj();
        obj.set_poller_id(_broker_state.poller_id());
        obj.set_poller_name(_broker_state.poller_name());
        obj.set_broker_name(_broker_state.broker_name());
        obj.set_peer_type(common::BROKER);
        if (match) {
          SPDLOG_LOGGER_INFO(
              _logger, "BBDO: engine configuration for '{}' is up to date",
              ec.broker_name());
          obj.set_need_update(false);
        } else {
          SPDLOG_LOGGER_INFO(_logger,
                             "BBDO: engine configuration for '{}' is "
                             "outdated",
                             ec.broker_name());
          /* engine_conf has a new version, it is sent to engine. And engine
           * will send its configuration to broker. */
          obj.set_need_update(true);
        }
        _write(engine_conf);
      }
    } break;
    default:
      stream::_handle_bbdo_event(d);
      break;
  }
}

/**
 * @brief Check if the poller configuration is up to date.
 *
 * @param poller_id The poller concerned.
 * @param expected_version The version of the configuration used by the poller.
 *
 * @return true if the configuration known by Broker has this version, false
 * otherwise.
 */
bool broker_stream::check_poller_configuration(
    uint64_t poller_id,
    const std::string& expected_version) {
  std::error_code ec;
  const std::filesystem::path& pollers_conf_dir =
      _broker_state.pollers_config_dir();
  if (!std::filesystem::is_directory(pollers_conf_dir, ec)) {
    if (ec)
      SPDLOG_LOGGER_ERROR(_logger, "Cannot access directory '{}': {}",
                          pollers_conf_dir.string(), ec.message());
    std::filesystem::create_directories(pollers_conf_dir, ec);
    if (ec) {
      SPDLOG_LOGGER_ERROR(_logger, "Cannot create directory '{}': {}",
                          pollers_conf_dir.string(), ec.message());
      return false;
    }
  }
  auto poller_dir = pollers_conf_dir / fmt::to_string(poller_id);
  if (!std::filesystem::is_directory(poller_dir, ec)) {
    if (ec)
      SPDLOG_LOGGER_ERROR(_logger, "Cannot access directory '{}': {}",
                          poller_dir.string(), ec.message());
    std::filesystem::create_directories(poller_dir, ec);
    if (ec)
      SPDLOG_LOGGER_ERROR(_logger, "Cannot create directory '{}': {}",
                          poller_dir.string(), ec.message());
    return false;
  }
  std::string current = common::hash_directory(poller_dir, ec);
  if (ec) {
    SPDLOG_LOGGER_ERROR(_logger, "Cannot access directory '{}': {}",
                        poller_dir.string(), ec.message());
    return false;
  }
  _broker_state.set_engine_configuration(poller_id, current);
  return current == expected_version;
}

}  // namespace com::centreon::broker::bbdo
