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

#include "com/centreon/broker/stats_exporter/broker_source.hh"

#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/stats/center.hh"
#include "com/centreon/common/pool.hh"

using namespace com::centreon::broker;
using namespace com::centreon::broker::stats_exporter;

/**
 * @brief The peers of the peer registry, with their type in lower case.
 */
std::vector<peer_view> live_source::peers() const {
  std::vector<peer_view> retval;
  for (const auto& p : config::applier::state::instance().connected_peers()) {
    peer_view& v = retval.emplace_back();
    v.poller_id = p.poller_id;
    v.poller_name = p.poller_name;
    v.broker_name = p.broker_name;
    v.type = absl::AsciiStrToLower(
        com::centreon::common::PeerType_Name(p.peer_type));
    v.connected_since = p.connected_since;
  }
  return retval;
}

/**
 * @brief Copies of the processing and SQL manager statistics; each getter of
 * stats::center takes its lock.
 */
void live_source::stats(ProcessingStats* processing,
                        SqlManagerStats* sql) const {
  auto center = config::applier::state::instance().center();
  center->get_processing_stats(processing);
  center->get_sql_manager_stats(sql);
}

size_t live_source::pool_size() const {
  return com::centreon::common::pool::instance().get_pool_size();
}

broker_identity live_source::identity() const {
  const auto& s = config::applier::state::instance();
  return {s.broker_name(), s.poller_id(), s.poller_name(),
          CENTREON_BROKER_VERSION};
}
