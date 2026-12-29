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

#include "broker/core/bbdo/cbmod_stream.hh"

#include "broker/core/bbdo/internal.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/common/file_system.hh"

namespace com::centreon::broker::bbdo {

/**
 * @brief Construct a new cbmod_stream object
 *
 * @param state The applier state of cbmod.
 * @param is_input true if we receive bbdo events such as broker input
 * @param grpc_serialized true if serialization is done by grpc stream only
 * @param extensions The extensions we can negotiate.
 */
cbmod_stream::cbmod_stream(
    config::applier::cbmod_state& state,
    bool is_input,
    bool grpc_serialized,
    const std::list<std::shared_ptr<io::extension>>& extensions)
    : stream(state, is_input, grpc_serialized, extensions),
      _cbmod_state{state} {}

/**
 * @brief The extended negotiation is supported when we have access to the
 * Engine configuration directory.
 *
 * @return true if it is supported, false otherwise.
 */
bool cbmod_stream::_supports_extended_negotiation() const {
  return !_cbmod_state.engine_config_dir().empty();
}

/**
 * @brief Send the version of our Engine configuration to Broker and wait for
 * its answer, to know if it needs an update.
 */
void cbmod_stream::_negotiate_engine_conf() {
  SPDLOG_LOGGER_DEBUG(_logger,
                      "BBDO: instance event sent to {} - supports "
                      "extended negotiation: {}",
                      _broker_name, _extended_negotiation);
  /* If we have an engine config directory and the Broker supports extended
   * negotiation, we send also an engine configuration event. And then we'll
   * wait for an answer from Broker. */
  if (_extended_negotiation && !_cbmod_state.engine_config_dir().empty()) {
    auto engine_conf = std::make_shared<bbdo::pb_engine_configuration>();
    auto& obj = engine_conf->mut_obj();
    obj.set_poller_id(_cbmod_state.poller_id());
    obj.set_poller_name(_cbmod_state.poller_name());
    obj.set_broker_name(_cbmod_state.broker_name());
    obj.set_peer_type(common::ENGINE);

    /* Time to fill the config version. */
    std::error_code ec;
    const std::string config_version =
        common::hash_directory(_cbmod_state.engine_config_dir(), ec);
    if (ec) {
      SPDLOG_LOGGER_ERROR(_logger, "BBDO: cannot access directory '{}': {}",
                          _cbmod_state.engine_config_dir().string(),
                          ec.message());
    }
    obj.set_engine_config_version(config_version);
    SPDLOG_LOGGER_INFO(
        _logger, "BBDO: engine configuration sent to peer '{}' with version {}",
        _broker_name, config_version);
    _write(engine_conf);
    std::shared_ptr<io::data> d;
    time_t deadline = time(nullptr) + 5;
    bool found = _wait_for_bbdo_event(pb_engine_configuration::static_type(), d,
                                      deadline);
    if (!found) {
      SPDLOG_LOGGER_WARN(
          _logger,
          "BBDO: no engine configuration received from peer '{}' as "
          "response",
          _broker_name);
      if (d) {
        SPDLOG_LOGGER_INFO(_logger,
                           "BBDO: received message of type {:x} instead of "
                           "pb_engine_configuration",
                           d->type());
      } else
        SPDLOG_LOGGER_INFO(_logger, "BBDO: no message received");
    } else {
      SPDLOG_LOGGER_DEBUG(
          _logger,
          "BBDO: engine configuration from peer '{}' received as expected",
          _broker_name);
      const EngineConfiguration& ec =
          std::static_pointer_cast<pb_engine_configuration>(d)->obj();

      if (!ec.need_update()) {
        SPDLOG_LOGGER_INFO(_logger,
                           "BBDO: No engine configuration update needed");
        _cbmod_state.set_broker_needs_update(ec.poller_id(), ec.poller_name(),
                                             ec.broker_name(), common::BROKER,
                                             false);
      } else {
        SPDLOG_LOGGER_INFO(_logger,
                           "BBDO: Engine configuration needs to be updated");
        _cbmod_state.set_broker_needs_update(ec.poller_id(), ec.poller_name(),
                                             ec.broker_name(), common::BROKER,
                                             true);
      }
    }
  } else {
    /* Legacy negotiation */
    _cbmod_state.set_peers_ready();
  }
}

/**
 * @brief Write an event to the stream. The Engine configuration is negotiated
 * just before the instance event.
 *
 * @param d Event to send.
 *
 * @return Number of events acknowledged.
 */
int32_t cbmod_stream::write(const std::shared_ptr<io::data>& d) {
  if (d->type() == neb::pb_instance::static_type())
    _negotiate_engine_conf();
  return stream::write(d);
}

}  // namespace com::centreon::broker::bbdo
