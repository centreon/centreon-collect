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
#ifndef CCB_BAM_TEST_DOWNTIME_SENDER_HH
#define CCB_BAM_TEST_DOWNTIME_SENDER_HH

#include <absl/container/flat_hash_set.h>
#include "com/centreon/broker/bam/kpi_service.hh"
#include "com/centreon/broker/bam/service_book.hh"
#include "com/centreon/broker/bbdo2_to_bbdo3.hh"
#include "com/centreon/broker/neb/downtime.hh"

namespace com::centreon::broker::bam::test {
/**
 * @brief Gives downtimes to KPIs the way monitoring_stream does: through a
 * service_book, which keeps the downtimes of each service. A BBDO 2 downtime
 * is converted first. The downtime is sent to the service of the KPI.
 */
class downtime_sender {
  service_book _book;
  absl::flat_hash_set<const kpi_service*> _listening;

  void _listen(const std::shared_ptr<kpi_service>& kpi) {
    if (_listening.insert(kpi.get()).second)
      _book.listen(kpi->get_host_id(), kpi->get_service_id(), kpi.get());
  }

 public:
  explicit downtime_sender(const std::shared_ptr<spdlog::logger>& logger)
      : _book{logger} {}

  void send(const std::shared_ptr<kpi_service>& kpi,
            const std::shared_ptr<neb::pb_downtime>& dt,
            io::stream* visitor) {
    _listen(kpi);
    dt->mut_obj().set_host_id(kpi->get_host_id());
    dt->mut_obj().set_service_id(kpi->get_service_id());
    _book.update(dt, visitor);
  }

  void send(const std::shared_ptr<kpi_service>& kpi,
            const std::shared_ptr<neb::downtime>& dt,
            io::stream* visitor) {
    dt->host_id = kpi->get_host_id();
    dt->service_id = kpi->get_service_id();
    send(kpi, std::static_pointer_cast<neb::pb_downtime>(bbdo2_to_bbdo3(dt)),
         visitor);
  }
};
}  // namespace com::centreon::broker::bam::test

#endif  // !CCB_BAM_TEST_DOWNTIME_SENDER_HH
