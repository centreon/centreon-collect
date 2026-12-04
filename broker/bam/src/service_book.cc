/**
 * Copyright 2014-2015, 2021-2024 Centreon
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

#include "com/centreon/broker/bam/service_book.hh"

#include "com/centreon/broker/bam/internal.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/neb/downtime.hh"
#include "com/centreon/broker/neb/service_status.hh"

using namespace com::centreon::broker::bam;

static constexpr bool time_is_undefined(uint64_t t) {
  return t == 0 || t == static_cast<uint64_t>(-1);
}

/**
 *  Make a service listener listen to service updates.
 *
 *  @param[in]     host_id     Host ID.
 *  @param[in]     service_id  Service ID.
 *  @param[in,out] listnr      Service listener.
 */
void service_book::listen(uint32_t host_id,
                          uint32_t service_id,
                          service_listener* listnr) {
  _logger->trace("BAM: service ({}, {}) added to service book", host_id,
                 service_id);
  auto [it, inserted] = _book.try_emplace(std::make_pair(host_id, service_id));
  if (inserted) {
    it->second.state.host_id = host_id;
    it->second.state.service_id = service_id;
  }
  it->second.listeners.push_back(listnr);
}

/**
 *  Remove a listener.
 *
 *  @param[in] host_id     Host ID.
 *  @param[in] service_id  Service ID.
 *  @param[in] listnr      Service listener.
 */
void service_book::unlisten(uint32_t host_id,
                            uint32_t service_id,
                            service_listener* listnr) {
  auto found = _book.find(std::make_pair(host_id, service_id));
  if (found != _book.end()) {
    found->second.listeners.remove_if(
        [listnr](service_listener* item) { return item == listnr; });
    /* The entry is kept, with the running downtimes of the service: a KPI
     * recreated by a reload listens to it again. purge() removes the entries
     * left without listener. */
  }
}

/**
 * @brief Remove the services nobody listens to any more. Called at the end
 * of a configuration application, once the objects are recreated.
 */
void service_book::purge() {
  absl::erase_if(
      _book, [](const auto& entry) { return entry.second.listeners.empty(); });
}

/**
 * @brief Propagate events of type neb::pb_acknowledgement to the concerned
 * services and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::pb_acknowledgement>& t,
                          io::stream* visitor) {
  auto found =
      _book.find(std::make_pair(t->obj().host_id(), t->obj().service_id()));
  if (found == _book.end())
    return;
  auto& svc_state = found->second.state;
  svc_state.acknowledged = time_is_undefined(t->obj().deletion_time());
  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Propagate events of type neb::acknowledgement to the concerned
 * services and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::acknowledgement>& t,
                          io::stream* visitor) {
  auto found = _book.find(std::make_pair(t->host_id, t->service_id));
  if (found == _book.end())
    return;
  auto& svc_state = found->second.state;
  svc_state.acknowledged = t->deletion_time.is_null();
  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Keep the running downtimes of the services and tell their listeners
 * (KPIs, BAs on their virtual service) when a service enters or leaves
 * downtime. A service is in downtime while at least one of its downtimes
 * runs.
 *
 * - A downtime not started yet changes nothing (DOWNTIME_ADD, also sent again
 *   for the running downtimes when Engine restarts).
 * - A known downtime announced again without end changes nothing.
 * - A downtime cancelled, ended or deleted is removed.
 * - The downtimes BAM sets for the inherited downtimes are not counted: the
 *   BA follows its inherited downtime itself.
 *
 * @param t The downtime.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::pb_downtime>& t,
                          io::stream* visitor) {
  const auto& dt = t->obj();
  auto found = _book.find(std::make_pair(dt.host_id(), dt.service_id()));
  if (found == _book.end())
    return;
  if (dt.author() == bam_downtime_author &&
      dt.comment_data() == bam_downtime_comment) {
    /* An inherited downtime as Engine holds it: followed apart, for the
     * reconciliation at the end of a re-announcement. */
    auto& bam_downtimes = found->second.bam_downtimes;
    bool bam_ends = dt.cancelled() ||
                    !time_is_undefined(dt.actual_end_time()) ||
                    !time_is_undefined(dt.deletion_time());
    if (bam_ends)
      bam_downtimes.erase(dt.id());
    else {
      bam_downtime_info& b = bam_downtimes[dt.id()];
      b.instance_id = dt.instance_id();
      if (_instance_state(dt.instance_id()) == instance_state::starting)
        b.reannounced = true;
    }
    _logger->trace("BAM: downtime {} on service ({}, {}) set by BAM {}",
                   dt.id(), dt.host_id(), dt.service_id(),
                   bam_ends ? "ended" : "announced");
    return;
  }

  /* Same rules as kpi_service before MON-212913: a started downtime without
   * actual end and not cancelled runs; the deletion time only tells that an
   * event is not a plain re-announcement. */
  bool running = dt.started() && time_is_undefined(dt.actual_end_time()) &&
                 !dt.cancelled();
  bool ends = dt.cancelled() || !time_is_undefined(dt.actual_end_time()) ||
              !time_is_undefined(dt.deletion_time());
  auto& downtimes = found->second.downtimes;
  bool was_in_downtime = !downtimes.empty();

  instance_state inst = _instance_state(dt.instance_id());
  time_t expected_end =
      dt.fixed() ? static_cast<time_t>(dt.end_time())
                 : static_cast<time_t>(dt.actual_start_time()) + dt.duration();

  auto known = downtimes.find(dt.id());
  if (!ends && known != downtimes.end()) {
    /* Engine announces again a downtime it had when it stopped: it goes on. */
    if (known->second.pending && inst == instance_state::starting) {
      known->second.pending = false;
      _logger->debug("BAM: downtime {} on service ({}, {}) confirmed by Engine",
                     dt.id(), dt.host_id(), dt.service_id());
    } else
      _logger->trace("BAM: downtime {} already known on service ({}, {})",
                     dt.id(), dt.host_id(), dt.service_id());
    return;
  }

  if (ends && known != downtimes.end() && inst == instance_state::stopped) {
    /* Engine removes all its downtimes when it stops, with the form of a real
     * end: the downtime waits for the restart of Engine to go on or end. */
    known->second.pending = true;
    _logger->debug(
        "BAM: downtime {} on service ({}, {}) removed by the stop of Engine, "
        "waiting for its restart",
        dt.id(), dt.host_id(), dt.service_id());
    return;
  }

  if (running && inst != instance_state::running && expected_end > 0 &&
      expected_end <= time(nullptr)) {
    /* Engine read in its retention a downtime already over: BAM may have
     * ended it at its scheduled end while Engine was stopped. */
    _logger->debug(
        "BAM: downtime {} on service ({}, {}) announced again but over since "
        "{}, ignored",
        dt.id(), dt.host_id(), dt.service_id(), expected_end);
    return;
  }

  if (running) {
    downtimes.emplace(dt.id(), downtime_info{dt.instance_id(), expected_end});
    _logger->debug("BAM: downtime {} starts on service ({}, {})", dt.id(),
                   dt.host_id(), dt.service_id());
    if (!was_in_downtime) {
      time_t at = time_is_undefined(dt.actual_start_time())
                      ? 0
                      : static_cast<time_t>(dt.actual_start_time());
      for (auto l : found->second.listeners)
        l->downtime_update(true, at, visitor);
    }
    return;
  }

  if (!ends) {
    _logger->trace("BAM: downtime {} not started yet on service ({}, {})",
                   dt.id(), dt.host_id(), dt.service_id());
    return;
  }

  downtimes.erase(dt.id());
  _logger->debug("BAM: downtime {} ends on service ({}, {})", dt.id(),
                 dt.host_id(), dt.service_id());
  /* An unknown downtime that ends (its start was before a Broker restart)
   * also takes the service out of downtime when no other one runs. */
  if (downtimes.empty()) {
    time_t at = 0;
    if (!time_is_undefined(dt.actual_end_time()))
      at = dt.actual_end_time();
    else if (!time_is_undefined(dt.deletion_time()))
      at = dt.deletion_time();
    for (auto l : found->second.listeners)
      l->downtime_update(false, at, visitor);
  }
}

/**
 * @brief Propagate events of type neb::service_status to the concerned services
 * and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::service_status>& t,
                          io::stream* visitor) {
  auto found = _book.find(std::make_pair(t->host_id, t->service_id));
  if (found == _book.end())
    return;
  auto& svc_state = found->second.state;
  svc_state.current_state = static_cast<State>(t->current_state);
  svc_state.last_hard_state = static_cast<State>(t->last_hard_state);
  svc_state.last_check = t->last_check;
  svc_state.state_type = t->state_type;

  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Propagate events of type neb::service_status to the concerned services
 * and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(
    const std::shared_ptr<neb::pb_adaptive_service_status>& t,
    io::stream* visitor) {
  auto obj = t->obj();
  auto found = _book.find(std::make_pair(obj.host_id(), obj.service_id()));
  if (found == _book.end())
    return;

  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Propagate events of type pb_service to the
 * concerned services and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::pb_service>& t,
                          io::stream* visitor) {
  auto found =
      _book.find(std::make_pair(t->obj().host_id(), t->obj().service_id()));
  if (found == _book.end())
    return;
  auto& svc_state = found->second.state;
  auto& o = t->obj();
  svc_state.last_check =
      time_is_undefined(o.last_check()) ? std::time(nullptr) : o.last_check();
  svc_state.last_hard_state = static_cast<State>(o.last_hard_state());
  svc_state.current_state = static_cast<State>(o.state());
  svc_state.state_type = o.state_type();

  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Propagate events of type pb_service_status to the
 * concerned services and then to the corresponding kpi.
 *
 * @param t The event to handle.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::pb_service_status>& t,
                          io::stream* visitor) {
  auto found =
      _book.find(std::make_pair(t->obj().host_id(), t->obj().service_id()));
  if (found == _book.end())
    return;
  auto& svc_state = found->second.state;
  auto& o = t->obj();
  svc_state.last_check =
      time_is_undefined(o.last_check()) ? std::time(nullptr) : o.last_check();
  svc_state.last_hard_state = static_cast<State>(o.last_hard_state());
  svc_state.current_state = static_cast<State>(o.state());
  svc_state.state_type = o.state_type();

  for (auto l : found->second.listeners)
    l->service_update(t, visitor);
}

/**
 * @brief Follow the state of an Engine instance: its stop, its restart and
 * the re-announcement of its downtimes (MON-212913).
 *
 * @param t The instance event.
 * @param visitor The stream to write into.
 */
void service_book::update(const std::shared_ptr<neb::pb_instance>& t,
                          io::stream* visitor [[maybe_unused]]) {
  const auto& obj = t->obj();
  instance_info& inst = _instances[obj.instance_id()];
  bool central =
      obj.instance_id() == config::applier::state::instance().poller_id();
  if (!obj.running()) {
    _logger->debug("BAM: Engine instance {} stopped", obj.instance_id());
    inst.state = instance_state::stopped;
    if (central)
      _suspend_inherited_downtime_commands(true);
    return;
  }

  /* Engine (re)starts: each known downtime of the instance must be announced
   * again before pb_instance_configuration(loaded). After a crash, no removal
   * was received: this is where they are caught. */
  _logger->debug("BAM: Engine instance {} starts, waiting for its downtimes",
                 obj.instance_id());
  inst.state = instance_state::starting;
  inst.start_time = obj.start_time();
  for (auto& [key, ssl] : _book) {
    for (auto& [id, info] : ssl.downtimes)
      if (info.instance_id == obj.instance_id())
        info.pending = true;
    for (auto& [id, info] : ssl.bam_downtimes)
      if (info.instance_id == obj.instance_id())
        info.reannounced = false;
  }
  /* After a crash, no running=false was received. */
  if (central)
    _suspend_inherited_downtime_commands(true);
}

/**
 * @brief Suspend or resume the inherited downtime commands of all the BAs.
 */
void service_book::_suspend_inherited_downtime_commands(bool suspended) {
  for (auto& [key, ssl] : _book)
    for (auto l : ssl.listeners)
      l->suspend_inherited_downtime_commands(suspended);
}

/**
 * @brief End of the re-announcement of the downtimes of an Engine instance:
 * the downtimes it did not announce again end, and the inherited downtimes
 * of the BAs are reconciled (MON-212913).
 *
 * @param t The instance configuration event.
 * @param visitor The stream to write into.
 */
void service_book::update(
    const std::shared_ptr<neb::pb_instance_configuration>& t,
    io::stream* visitor) {
  const auto& obj = t->obj();
  if (!obj.loaded())
    return;
  auto found = _instances.find(obj.poller_id());
  /* A reload of Engine only sends loaded=true: nothing was announced again. */
  if (found == _instances.end() ||
      found->second.state != instance_state::starting) {
    _logger->trace("BAM: Engine instance {} reloaded, nothing to reconcile",
                   obj.poller_id());
    return;
  }

  time_t start_time = found->second.start_time;
  for (auto& [key, ssl] : _book) {
    std::vector<std::pair<uint64_t, time_t>> to_end;
    for (auto& [id, info] : ssl.downtimes)
      if (info.instance_id == obj.poller_id() && info.pending)
        to_end.emplace_back(id, info.expected_end > 0
                                    ? std::min(info.expected_end, start_time)
                                    : start_time);
    for (auto& [id, at] : to_end) {
      _logger->debug(
          "BAM: downtime {} on service ({}, {}) not announced again by Engine, "
          "ended at {}",
          id, key.first, key.second, at);
      _end_downtime(ssl, id, at, visitor);
    }
  }
  found->second.state = instance_state::running;

  /* The central Engine holds the BA virtual services: reconcile the inherited
   * downtimes with the BAM downtimes it announced again. */
  if (obj.poller_id() != config::applier::state::instance().poller_id())
    return;
  _suspend_inherited_downtime_commands(false);
  for (auto& [key, ssl] : _book) {
    size_t reannounced = 0;
    absl::erase_if(ssl.bam_downtimes, [&](const auto& entry) {
      if (entry.second.instance_id != obj.poller_id())
        return false;
      if (entry.second.reannounced) {
        ++reannounced;
        return false;
      }
      return true;
    });
    for (auto l : ssl.listeners)
      l->reconcile_inherited_downtime(reannounced, visitor);
  }
}

/**
 * @brief End the downtimes whose scheduled end is passed while their Engine
 * does not come back to confirm or end them (MON-212913). Called from
 * monitoring_stream::write() and flush(), without timer.
 *
 * @param now The current time.
 * @param visitor The stream to write into.
 */
void service_book::expire_downtimes(time_t now, io::stream* visitor) {
  for (auto& [key, ssl] : _book) {
    std::vector<std::pair<uint64_t, time_t>> to_end;
    for (auto& [id, info] : ssl.downtimes) {
      if (info.expected_end <= 0)
        continue;
      if ((info.pending && info.expected_end <= now) ||
          info.expected_end + expiration_margin <= now)
        to_end.emplace_back(id, info.expected_end);
    }
    for (auto& [id, at] : to_end) {
      _logger->debug(
          "BAM: downtime {} on service ({}, {}) ended at its scheduled end {}, "
          "Engine did not end it",
          id, key.first, key.second, at);
      _end_downtime(ssl, id, at, visitor);
    }
  }
}

/**
 * @brief The state of an Engine instance, running when unknown.
 */
service_book::instance_state service_book::_instance_state(
    uint64_t instance_id) const {
  auto found = _instances.find(instance_id);
  return found == _instances.end() ? instance_state::running
                                   : found->second.state;
}

/**
 * @brief End a known downtime of a service, and tell the listeners when the
 * service is no longer in downtime.
 */
void service_book::_end_downtime(service_state_listeners& ssl,
                                 uint64_t downtime_id,
                                 time_t at,
                                 io::stream* visitor) {
  ssl.downtimes.erase(downtime_id);
  if (ssl.downtimes.empty())
    for (auto l : ssl.listeners)
      l->downtime_update(false, at, visitor);
}

/**
 * @brief The states of the services and of the Engine instances, as saved in
 * the cache.
 *
 * @return The state to save.
 */
com::centreon::broker::ServicesBookState service_book::services_state() const {
  ServicesBookState to_save;
  for (auto it = _book.begin(); it != _book.end(); ++it) {
    auto& state = it->second.state;
    auto* svc = to_save.add_service();
    svc->set_host_id(state.host_id);
    svc->set_service_id(state.service_id);
    svc->set_current_state(state.current_state);
    svc->set_last_hard_state(state.last_hard_state);
    svc->set_last_check(state.last_check);
    svc->set_state_type(state.state_type);
    svc->set_acknowledged(state.acknowledged);
  }
  /* A Broker restarted while an Engine is stopped or starting must keep
   * waiting for it, with the downtimes it has to announce again: the storage
   * database holds them as ended, so monitoring_stream::_seed_downtimes() does
   * not find them. */
  absl::flat_hash_map<uint64_t, InstanceState*> saved;
  for (auto& [id, info] : _instances) {
    if (info.state == instance_state::running)
      continue;
    auto* inst = to_save.add_instance();
    inst->set_instance_id(id);
    inst->set_state(static_cast<uint32_t>(info.state));
    inst->set_start_time(info.start_time);
    saved.emplace(id, inst);
  }
  if (!saved.empty()) {
    for (auto& [key, ssl] : _book) {
      for (auto& [id, info] : ssl.downtimes) {
        if (!info.pending)
          continue;
        auto found = saved.find(info.instance_id);
        if (found == saved.end())
          continue;
        auto* dt = found->second->add_downtime();
        dt->set_host_id(key.first);
        dt->set_service_id(key.second);
        dt->set_id(id);
        dt->set_expected_end(info.expected_end);
      }
    }
  }
  return to_save;
}

/**
 * @brief Save the services states from the service_book to the cache. The cache
 * must be open with write mode, otherwise, this function throws an exception.
 *
 * @param cache The persistent cache to receive data.
 */
void service_book::save_to_cache(persistent_cache& cache) const {
  auto to_save_ptr = std::make_shared<pb_services_book_state>();
  to_save_ptr->mut_obj() = services_state();
  cache.add(to_save_ptr);
}

/**
 * @brief Restore from the ServicesBookState the states of all the services
 * involved in BAs.
 *
 * @param state A ServicesBookState get from the cache.
 */
void service_book::apply_services_state(const ServicesBookState& state) {
  _logger->trace("BAM: applying services state from cache");
  for (auto& svc : state.service()) {
    auto found = _book.find(std::make_pair(svc.host_id(), svc.service_id()));
    if (found == _book.end())
      continue;
    auto& svc_state = found->second.state;
    svc_state.current_state = svc.current_state();
    svc_state.last_hard_state = svc.last_hard_state();
    svc_state.last_check = svc.last_check();
    svc_state.state_type = svc.state_type();
    svc_state.acknowledged = svc.acknowledged();
    for (auto l : found->second.listeners)
      l->service_update(svc_state);
  }
  for (auto& inst : state.instance()) {
    if (inst.state() > static_cast<uint32_t>(instance_state::starting))
      continue;
    instance_info& info = _instances[inst.instance_id()];
    info.state = static_cast<instance_state>(inst.state());
    info.start_time = inst.start_time();
    _logger->debug("BAM: Engine instance {} restored as {}", inst.instance_id(),
                   inst.state());
    /* Its downtimes waiting for their re-announcement: the KPIs are still in
     * downtime from their last event, they will end them if Engine does not
     * announce them again (MON-212913). */
    for (auto& dt : inst.downtime()) {
      auto svc = _book.find(std::make_pair(dt.host_id(), dt.service_id()));
      if (svc == _book.end())
        continue;
      downtime_info& d = svc->second.downtimes[dt.id()];
      d.instance_id = inst.instance_id();
      d.expected_end = dt.expected_end();
      d.pending = true;
      _logger->debug(
          "BAM: downtime {} on service ({}, {}) restored, waiting for Engine",
          dt.id(), dt.host_id(), dt.service_id());
    }
    if (inst.instance_id() == config::applier::state::instance().poller_id())
      _suspend_inherited_downtime_commands(true);
  }
  _logger->trace("BAM: Services state applied from cache");
}
