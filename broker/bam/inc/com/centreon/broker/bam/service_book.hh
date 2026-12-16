/**
 * Copyright 2014-2015, 2024 Centreon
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

#ifndef CCB_BAM_SERVICE_BOOK_HH
#define CCB_BAM_SERVICE_BOOK_HH

#include <absl/container/btree_set.h>

#include "com/centreon/broker/bam/service_state.hh"
#include "com/centreon/broker/persistent_cache.hh"

namespace com::centreon::broker {

// Forward declarations.
namespace neb {
class acknowledgement;
class downtime;
class service_status;
}  // namespace neb

namespace bam {
// Forward declarations.
class service_listener;

/**
 *  @class service_book service_book.hh
 * "com/centreon/broker/bam/service_book.hh"
 *  @brief Propagate service updates.
 *
 *  Propagate updates of services to service listeners.
 */
class service_book {
 public:
  /* Author and comment of the downtimes BAM sets on the BA virtual services
   * for the inherited downtimes. */
  static constexpr std::string_view bam_downtime_author =
      "Centreon Broker BAM Module";
  static constexpr std::string_view bam_downtime_comment =
      "Automatic downtime triggered by BA downtime inheritance";

 private:
  /* A running downtime of a service. */
  struct downtime_info {
    uint64_t instance_id = 0;
    /* Its scheduled end: end_time if fixed, start + duration if flexible.
     * Never changed once the downtime is in _by_end, whose key it is part
     * of. */
    time_t expected_end = 0;
    /* Its Engine stopped or restarted: it holds the service in downtime
     * until Engine announces it again, or it ends (see update(pb_instance)).
     */
    bool pending = false;
  };
  /* State of an Engine instance, as its pb_instance and
   * pb_instance_configuration events tell it. */
  /* Values saved in the cache (InstanceState.state). starting: Engine runs
   * and announces its downtimes again, until loaded=true; BAM is in step with
   * it only once it is running again. */
  enum class instance_state : uint32_t {
    running = 0,
    stopped = 1,
    starting = 2
  };
  struct instance_info {
    instance_state state = instance_state::running;
    /* Start time of its current execution. */
    time_t start_time = 0;
  };
  /* A downtime whose scheduled end is passed by this margin ends, even if its
   * Engine never sends its end (poller removed without stopping). */
  static constexpr time_t expiration_margin = 600;
  /* A downtime set by BAM on a BA virtual service (inherited downtime). */
  struct bam_downtime_info {
    uint64_t instance_id = 0;
    /* Announced again during the current re-announcement of its Engine. */
    bool reannounced = false;
  };
  struct service_state_listeners {
    std::list<service_listener*> listeners;
    service_state state;
    /* The running downtimes of the service, by Engine id. */
    absl::flat_hash_map<uint64_t, downtime_info> downtimes;
    /* The downtimes set by BAM on the service, by Engine id: not counted in
     * downtimes, reconciled with the inherited downtime of the BA. */
    absl::flat_hash_map<uint64_t, bam_downtime_info> bam_downtimes;
  };
  using service_key = std::pair<uint64_t, uint64_t>;
  absl::flat_hash_map<service_key, service_state_listeners> _book;
  /* The downtimes of _book with a scheduled end, ordered by this end, so that
   * expire_downtimes() only visits the ones whose end is passed. Kept in step
   * with the downtimes maps by _add_downtime() and _erase_downtime(). */
  absl::btree_set<std::tuple<time_t /* expected_end */,
                             service_key,
                             uint64_t /* downtime id */>>
      _by_end;
  absl::flat_hash_map<uint64_t, instance_info> _instances;
  /* The inherited downtime commands are suspended (central Engine stopped or
   * announcing its downtimes again): also given to the listeners added
   * meanwhile, a BA created by a reload for example. */
  bool _inherited_commands_suspended = false;

  instance_state _instance_state(uint64_t instance_id) const;
  void _suspend_inherited_downtime_commands(bool suspended);
  bool _add_downtime(const service_key& key,
                     service_state_listeners& ssl,
                     uint64_t downtime_id,
                     const downtime_info& info);
  void _erase_downtime(const service_key& key,
                       service_state_listeners& ssl,
                       uint64_t downtime_id);
  void _end_downtime(const service_key& key,
                     service_state_listeners& ssl,
                     uint64_t downtime_id,
                     time_t at,
                     io::stream* visitor);
  std::shared_ptr<spdlog::logger> _logger;

 public:
  service_book(const std::shared_ptr<spdlog::logger>& logger)
      : _logger{logger} {}
  ~service_book() noexcept = default;
  service_book(const service_book&) = delete;
  service_book& operator=(const service_book&) = delete;
  void listen(uint32_t host_id, uint32_t service_id, service_listener* listnr);
  bool has_user_downtime(uint32_t host_id, uint32_t service_id) const;
  void unlisten(uint32_t host_id,
                uint32_t service_id,
                service_listener* listnr);
  void purge();
  void update(const std::shared_ptr<neb::acknowledgement>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_acknowledgement>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_downtime>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::service_status>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_service>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_service_status>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_adaptive_service_status>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_instance>& t,
              io::stream* visitor = nullptr);
  void update(const std::shared_ptr<neb::pb_instance_configuration>& t,
              io::stream* visitor = nullptr);
  void expire_downtimes(time_t now, io::stream* visitor = nullptr);
  ServicesBookState services_state() const;
  void save_to_cache(persistent_cache& cache) const;
  void apply_services_state(const ServicesBookState& state);

  /* For the tests. */
  size_t downtimes_count() const;
  size_t indexed_downtimes_count() const { return _by_end.size(); }
};
}  // namespace bam

}  // namespace com::centreon::broker

#endif  // !CCB_BAM_SERVICE_BOOK_HH
