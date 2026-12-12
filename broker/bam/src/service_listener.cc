/**
 * Copyright 2014-2015 Centreon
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

#include "com/centreon/broker/bam/service_listener.hh"

using namespace com::centreon::broker::bam;

/**
 *  Notify of a service status update.
 *
 *  @param[in]  status   Service status.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(const service_state& state
                                      [[maybe_unused]]) {}

/**
 *  Notify of a service status update.
 *
 *  @param[in]  status   Service status.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(
    const std::shared_ptr<neb::service_status>& status [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}

/**
 *  Notify of a service status update.
 *
 *  @param[in]  status   Service status.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(
    const std::shared_ptr<neb::pb_service>& status [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}

/**
 *  Notify of a service status update.
 *
 *  @param[in]  status   Service status.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(
    const std::shared_ptr<neb::pb_service_status>& status [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}

/**
 * @brief Notify of a service status update (usually used for downtimes).
 *
 * @param [[maybe_unused]]
 * @param [[maybe_unused]]
 */
void service_listener::service_update(
    const std::shared_ptr<neb::pb_adaptive_service_status>& status
    [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}
/**
 *  Notify of a protobuf acknowledgement.
 *
 *  @param[in]  ack      Acknowledgement.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(
    const std::shared_ptr<neb::pb_acknowledgement>& ack [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}

/**
 *  Notify of an acknowledgement.
 *
 *  @param[in]  ack      Acknowledgement.
 *  @param[out] visitor  Visitor.
 */
void service_listener::service_update(
    const std::shared_ptr<neb::acknowledgement>& ack [[maybe_unused]],
    io::stream* visitor [[maybe_unused]]) {}

/**
 *  Notify that the service entered or left downtime. service_book keeps the
 *  downtimes of each service and calls this on transitions only.
 *
 *  @param[in]  in_downtime  Whether the service is now in downtime.
 *  @param[in]  at           Date of the transition, 0 when unknown.
 *  @param[out] visitor      Visitor.
 */
void service_listener::downtime_update(bool in_downtime [[maybe_unused]],
                                       time_t at [[maybe_unused]],
                                       io::stream* visitor [[maybe_unused]]) {}

/**
 *  While the central Engine is stopped or announces its downtimes again, no
 *  inherited downtime is set or removed: the reconciliation does it at its
 *  end.
 *
 *  @param[in] suspended  Whether the commands are suspended.
 */
void service_listener::suspend_inherited_downtime_commands(bool suspended
                                                           [[maybe_unused]]) {}

/**
 *  End of the re-announcement of the central Engine: compare the inherited
 *  downtime wanted with the BAM downtimes Engine announced again on the
 *  service.
 *
 *  @param[in]  engine_bam_downtimes  BAM downtimes Engine announced again.
 *  @param[out] visitor               Visitor.
 */
void service_listener::reconcile_inherited_downtime(size_t engine_bam_downtimes
                                                    [[maybe_unused]],
                                                    io::stream* visitor
                                                    [[maybe_unused]]) {}
