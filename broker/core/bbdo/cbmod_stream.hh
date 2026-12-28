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

#ifndef CCB_BBDO_CBMOD_STREAM_HH
#define CCB_BBDO_CBMOD_STREAM_HH

#include "broker/core/bbdo/stream.hh"
#include "com/centreon/broker/config/applier/cbmod_state.hh"

namespace com::centreon::broker::bbdo {
/**
 *  @class cbmod_stream cbmod_stream.hh "broker/core/bbdo/cbmod_stream.hh"
 *  @brief BBDO stream of cbmod.
 *
 *  Before sending the instance event, it sends to Broker the version of the
 *  Engine configuration and waits for its answer.
 */
class cbmod_stream : public stream {
  config::applier::cbmod_state& _cbmod_state;

  void _negotiate_engine_conf();

 protected:
  bool _supports_extended_negotiation() const override;

 public:
  cbmod_stream(
      config::applier::cbmod_state& state,
      bool is_input,
      bool grpc_serialized = false,
      const std::list<std::shared_ptr<io::extension>>& extensions = {});
  int32_t write(const std::shared_ptr<io::data>& d) override;
};
}  // namespace com::centreon::broker::bbdo

#endif  // !CCB_BBDO_CBMOD_STREAM_HH
