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

#ifndef CCB_BBDO_STREAM_HH
#define CCB_BBDO_STREAM_HH

#include "bbdo/bbdo.pb.h"
#include "bbdo/common.pb.h"
#include "broker/core/bbdo/basic_stream.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/io/extension.hh"

namespace com::centreon::broker::bbdo {
/**
 *  @class stream stream.hh "broker/core/bbdo/stream.hh"
 *  @brief BBDO stream connected to a peer.
 *
 *  It adds to basic_stream the negotiation with the peer. What depends on the
 *  side of the connection we are on is in the derived classes: broker_stream
 *  for cbd and cbmod_stream for cbmod.
 */
class stream : public basic_stream {
  config::applier::state& _state;
  bool _negotiate = true;

  /**
   * It is possible to mix bbdo stream with others like tls or compression.
   * This list of extensions provides a simple access to others ones with
   * their configuration.
   */
  std::list<std::shared_ptr<io::extension>> _extensions;

  std::string _get_extension_names(bool mandatory) const;
  std::shared_ptr<io::data> _make_welcome(const std::string& extensions) const;

 protected:
  /* Poller Name of the peer: used since BBDO 3.0.1 */
  std::string _poller_name;
  /* Broker Name of the peer: used since BBDO 3.0.1 */
  std::string _broker_name;
  /* ID of the peer poller: used since BBDO 3.0.1 */
  uint64_t _poller_id = 0u;
  /* True if the peer supports extended negotiation */
  bool _extended_negotiation = false;
  /* Type of the peer: used since BBDO 3.0.1 */
  common::PeerType _peer_type = common::UNKNOWN;

  /**
   * @brief Tell if we announce to the peer that we support the extended
   * negotiation.
   *
   * @return true if we support it, false otherwise.
   */
  virtual bool _supports_extended_negotiation() const = 0;

 public:
  enum negotiation_type { negotiate_first = 1, negotiate_second, negotiated };

  stream(config::applier::state& state,
         bool is_input,
         bool grpc_serialized,
         const std::list<std::shared_ptr<io::extension>>& extensions);
  int32_t stop() override;
  void negotiate(negotiation_type neg);
  void set_negotiate(bool negotiate);
  std::list<std::string> get_running_config();
  void statistics(nlohmann::json& tree) const override;
};
}  // namespace com::centreon::broker::bbdo

#endif  // !CCB_BBDO_STREAM_HH
