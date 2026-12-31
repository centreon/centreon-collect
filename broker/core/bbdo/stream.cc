/**
 * Copyright 2013,2017-2023 Centreon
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

#include "broker/core/bbdo/stream.hh"

#include <absl/strings/ascii.h>
#include <absl/strings/str_split.h>

#include "bbdo/bbdo/version_response.hh"
#include "broker/core/bbdo/internal.hh"
#include "com/centreon/broker/io/protocols.hh"
#include "com/centreon/exceptions/msg_fmt.hh"

using namespace com::centreon::exceptions;

namespace com::centreon::broker::bbdo {

/**
 * @brief Construct a new stream object
 *
 * @param state The applier state of the process.
 * @param is_input true if we receive bbdo events such as broker input
 * @param grpc_serialized true if serialization is done by grpc stream only
 * @param extensions The extensions we can negotiate.
 */
stream::stream(config::applier::state& state,
               bool is_input,
               bool grpc_serialized,
               const std::list<std::shared_ptr<io::extension>>& extensions)
    : basic_stream(is_input, grpc_serialized),
      _state{state},
      _extensions{extensions} {}

/**
 * @brief Stop the stream and forget the peer.
 *
 * @return The number of events to acknowledge.
 */
int32_t stream::stop() {
  int32_t retval = basic_stream::stop();
  if (_poller_id && !_broker_name.empty() && !_poller_name.empty())
    _state.remove_peer(_poller_id, _poller_name, _broker_name);
  return retval;
}

/**
 * @brief Get the names of our extensions.
 *
 * @param mandatory true to get only the mandatory extensions, false to get also
 * the optional ones.
 *
 * @return The names separated by spaces.
 */
std::string stream::_get_extension_names(bool mandatory) const {
  std::string retval;
  if (mandatory)
    for (auto& e : _extensions) {
      if (e->is_mandatory()) {
        if (!retval.empty())
          retval.append(" ");
        retval.append(e->name());
      }
    }
  else
    for (auto& e : _extensions) {
      if (e->is_optional() || e->is_mandatory()) {
        if (!retval.empty())
          retval.append(" ");
        retval.append(e->name());
      }
    }
  return retval;
}

/**
 * @brief Build the welcome packet that introduces us to the peer.
 *
 * @param extensions The names of the extensions we announce.
 *
 * @return The welcome packet.
 */
std::shared_ptr<io::data> stream::_make_welcome(
    const std::string& extensions) const {
  auto welcome{std::make_shared<pb_welcome>()};
  auto& obj = welcome->mut_obj();
  obj.mutable_version()->set_major(_bbdo_version.major_v);
  obj.mutable_version()->set_minor(_bbdo_version.minor_v);
  obj.mutable_version()->set_patch(_bbdo_version.patch);
  obj.set_extensions(extensions);
  obj.set_poller_id(_state.poller_id());
  obj.set_poller_name(_state.poller_name());
  obj.set_broker_name(_state.broker_name());
  obj.set_peer_type(_state.peer_type());
  obj.set_extended_negotiation(_supports_extended_negotiation());
  return welcome;
}

/**
 *  Negotiate features with peer.
 *
 *  @param[in] neg  Negotiation type.
 */
void stream::negotiate(stream::negotiation_type neg) {
  SPDLOG_LOGGER_TRACE(_logger, "BBDO: negotiate");
  std::string extensions;
  if (!_negotiate) {
    SPDLOG_LOGGER_INFO(_logger, "BBDO: negotiation disabled.");
    extensions = _get_extension_names(true);
  } else
    extensions = _get_extension_names(false);

  bbdo::bbdo_version v300(3, 0, 0);

  // Send our own packet if we should be first.
  if (neg == negotiate_first) {
    SPDLOG_LOGGER_DEBUG(
        _logger, "BBDO: sending welcome packet (available extensions: {})",
        extensions);
    /* if _negotiate, we send all the extensions we would like to have,
     * otherwise we only send the mandatory extensions */
    if (_bbdo_version.total_version <= v300.total_version) {
      auto welcome_packet{
          std::make_shared<version_response>(_bbdo_version, extensions)};
      _write(welcome_packet);
    } else {
      _write(_make_welcome(extensions));
    }
  }

  // Read peer packet.
  SPDLOG_LOGGER_DEBUG(_logger, "BBDO: retrieving welcome packet of peer");
  std::shared_ptr<io::data> d;
  time_t deadline;
  if (_timeout == (time_t)-1)
    deadline = (time_t)-1;
  else
    deadline = time(nullptr) + _timeout;

  _read_any(d, deadline);
  if (!d || (d->type() != version_response::static_type() &&
             d->type() != pb_welcome::static_type())) {
    std::string msg;
    if (d)
      msg = fmt::format(
          "BBDO: invalid protocol header, aborting connection: waiting for "
          "message of type '{}' but received type is {}",
          _bbdo_version.total_version > v300.total_version ? "pb_welcome"
                                                           : "version_response",
          d->type());
    else
      msg = fmt::format(
          "BBDO: invalid protocol header, aborting connection: waiting for "
          "message of type '{}' but nothing received",
          _bbdo_version.total_version > v300.total_version
              ? "pb_welcome"
              : "version_response");
    SPDLOG_LOGGER_ERROR(_logger, msg);
    throw msg_fmt(msg);
  }

  std::string peer_extensions;
  _extended_negotiation = false;

  if (d->type() == version_response::static_type()) {
    std::shared_ptr<version_response> v(
        std::static_pointer_cast<version_response>(d));
    bbdo_version other_version(v->bbdo_major, v->bbdo_minor, v->bbdo_patch);
    if (v->bbdo_major != _bbdo_version.major_v) {
      SPDLOG_LOGGER_ERROR(
          _logger,
          "BBDO: peer is using protocol version {}.{}.{} whereas we're using "
          "protocol version {}.{}.{}",
          v->bbdo_major, v->bbdo_minor, v->bbdo_patch, _bbdo_version.major_v,
          _bbdo_version.minor_v, _bbdo_version.patch);
      throw msg_fmt(
          "BBDO: peer is using protocol version {}.{}.{}"
          " whereas we're using protocol version {}.{}.{}",
          v->bbdo_major, v->bbdo_minor, v->bbdo_patch, _bbdo_version.major_v,
          _bbdo_version.minor_v, _bbdo_version.patch);
    }
    SPDLOG_LOGGER_INFO(
        _logger,
        "BBDO: peer is using protocol version {}.{}.{}, we're using version "
        "{}.{}.{}",
        v->bbdo_major, v->bbdo_minor, v->bbdo_patch, _bbdo_version.major_v,
        _bbdo_version.minor_v, _bbdo_version.patch);

    // Send our own packet if we should be second.
    if (neg == negotiate_second) {
      SPDLOG_LOGGER_DEBUG(
          _logger, "BBDO: sending welcome packet (available extensions: {})",
          extensions);
      if (other_version < _bbdo_version) {
        _bbdo_version = other_version;
        SPDLOG_LOGGER_INFO(_logger, "bbdo version downgraded to {}.{}.{}",
                           _bbdo_version.major_v, _bbdo_version.minor_v,
                           _bbdo_version.patch);
      }

      /* if _negotiate, we send all the extensions we would like to have,
       * otherwise we only send the mandatory extensions */
      auto welcome_packet(
          std::make_shared<version_response>(_bbdo_version, extensions));
      _write(welcome_packet);
      _substream->flush();
    }
    peer_extensions = v->extensions;
  } else {
    std::shared_ptr<pb_welcome> w(std::static_pointer_cast<pb_welcome>(d));
    const auto& pb_version = w->obj().version();
    bbdo_version other_version(pb_version.major(), pb_version.minor(),
                               pb_version.patch());
    if (pb_version.major() != _bbdo_version.major_v) {
      SPDLOG_LOGGER_ERROR(
          _logger,
          "BBDO: peer is using protocol version {}.{}.{} whereas we're using "
          "protocol version {}.{}.{}",
          pb_version.major(), pb_version.minor(), pb_version.patch(),
          _bbdo_version.major_v, _bbdo_version.minor_v, _bbdo_version.patch);
      throw msg_fmt(
          "BBDO: peer is using protocol version {}.{}.{}"
          " whereas we're using protocol version {}.{}.{}",
          pb_version.major(), pb_version.minor(), pb_version.patch(),
          _bbdo_version.major_v, _bbdo_version.minor_v, _bbdo_version.patch);
    }
    SPDLOG_LOGGER_INFO(
        _logger,
        "BBDO: peer is using protocol version {}.{}.{}, we're using version "
        "{}.{}.{}",
        pb_version.major(), pb_version.minor(), pb_version.patch(),
        _bbdo_version.major_v, _bbdo_version.minor_v, _bbdo_version.patch);

    // Send our own packet if we should be second.
    if (neg == negotiate_second) {
      SPDLOG_LOGGER_DEBUG(
          _logger, "BBDO: sending welcome packet (available extensions: {})",
          extensions);
      if (other_version < _bbdo_version) {
        _bbdo_version = other_version;
        SPDLOG_LOGGER_INFO(_logger, "bbdo version downgraded to {}.{}.{}",
                           _bbdo_version.major_v, _bbdo_version.minor_v,
                           _bbdo_version.patch);
      }

      /* if _negotiate, we send all the extensions we would like to have,
       * otherwise we only send the mandatory extensions */
      _write(_make_welcome(extensions));
      _substream->flush();
    }
    peer_extensions = w->obj().extensions();
    _poller_id = w->obj().poller_id();
    _poller_name = w->obj().poller_name();
    _broker_name = w->obj().broker_name();

    _peer_type = w->obj().peer_type();
    if (_peer_type != common::UNKNOWN) {
      /* We are in the bbdo stream, _poller_id, _broker_name,
       * _extended_negotiation are informations about the peer, not us. */
      _extended_negotiation = true;
    }
  }

  // Negotiation.
  std::list<std::string> running_config = get_running_config();

  // Apply negotiated extensions.
  SPDLOG_LOGGER_INFO(
      _logger, "BBDO: we have extensions '{}' and peer has '{}'", extensions,
      fmt::string_view(peer_extensions.data(), peer_extensions.size()));
  std::list<std::string_view> peer_ext{absl::StrSplit(peer_extensions, ' ')};
  for (auto& ext : _extensions) {
    // Find matching extension in peer extension list.
    auto peer_it{std::find(peer_ext.begin(), peer_ext.end(), ext->name())};
    // Apply extension if found.
    if (peer_it != peer_ext.end()) {
      if (std::find(running_config.begin(), running_config.end(),
                    ext->name()) == running_config.end()) {
        SPDLOG_LOGGER_INFO(_logger, "BBDO: applying extension '{}'",
                           ext->name());
        for (std::map<std::string, io::protocols::protocol>::const_iterator
                 proto_it = io::protocols::instance().begin(),
                 proto_end = io::protocols::instance().end();
             proto_it != proto_end; ++proto_it) {
          if (absl::EqualsIgnoreCase(proto_it->first, ext->name())) {
            std::shared_ptr<io::stream> s{
                proto_it->second.endpntfactry->new_stream(
                    _substream, neg == negotiate_second, ext->options())};
            set_substream(s);
            break;
          }
        }
      } else
        SPDLOG_LOGGER_INFO(_logger, "BBDO: extension '{}' already configured",
                           ext->name());
    } else {
      /* TLS set to 'yes' is a security requirement: going on in clear would let
       * any peer send its data without encryption nor certificate check. */
      if (ext->is_mandatory() && ext->name() == "TLS") {
        std::string msg = fmt::format(
            "BBDO: connection refused: extension 'TLS' is set to 'yes' in the "
            "configuration but peer {} does not support it",
            _broker_name.empty() ? peer() : fmt::format("'{}'", _broker_name));
        SPDLOG_LOGGER_ERROR(_logger, msg);
        throw msg_fmt(msg);
      }
      if (ext->is_mandatory()) {
        SPDLOG_LOGGER_ERROR(
            _logger,
            "BBDO: extension '{}' is set to 'yes' in the configuration but "
            "cannot be activated because of peer configuration.",
            ext->name());
      }
      if (std::find(running_config.begin(), running_config.end(),
                    ext->name()) != running_config.end()) {
        SPDLOG_LOGGER_INFO(_logger, "BBDO: extension '{}' no more needed",
                           ext->name());
        auto substream = get_substream();
        if (substream->get_name() == ext->name()) {
          auto subsubstream = substream->get_substream();
          set_substream(subsubstream);
        } else {
          while (substream) {
            auto parent = substream;
            substream = substream->get_substream();
            if (substream->get_name() == ext->name()) {
              parent->set_substream(substream->get_substream());
              break;
            }
          }
        }
      }
    }
  }

  /* With old BBDO, we don't have poller_id nor poller name available. */
  if (_poller_id > 0 && !_broker_name.empty()) {
    _state.add_peer(_poller_id, _poller_name, _broker_name, _peer_type,
                    _extended_negotiation);
  }
  SPDLOG_LOGGER_TRACE(_logger, "Negotiation done.");
}

/**
 * @brief Get the names of the layers currently under this stream.
 *
 * @return A list of names, the closest layer first.
 */
std::list<std::string> stream::get_running_config() {
  std::list<std::string> retval;
  std::shared_ptr<io::stream> substream = get_substream();
  while (substream) {
    retval.push_back(substream->get_name());
    substream = substream->get_substream();
  }
  return retval;
}

/**
 *  Set whether or not the stream should negotiate features.
 *
 *  @param[in] negotiate  True if the stream should negotiate features.
 */
void stream::set_negotiate(bool negotiate) {
  _negotiate = negotiate;
}

/**
 *  Get statistics.
 *
 *  @param[out] tree Output tree.
 */
void stream::statistics(nlohmann::json& tree) const {
  basic_stream::statistics(tree);
  /* The peer, known once negotiated: the stats_exporter output counts the
   * events received from each poller with it. */
  if (_poller_id > 0) {
    tree["peer_poller_id"] = _poller_id;
    tree["peer_poller_name"] = _poller_name;
    tree["peer_broker_name"] = _broker_name;
    tree["peer_type"] =
        absl::AsciiStrToLower(common::PeerType_Name(_peer_type));
  }
}

}  // namespace com::centreon::broker::bbdo
