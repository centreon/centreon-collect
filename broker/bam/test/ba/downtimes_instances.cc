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

/* Downtimes of BAs and KPIs across Engine stops, crashes, restarts and
 * reloads, and the reconciliation of the inherited downtimes of the BAs with
 * what Engine announces again (D6).
 *
 * When Engine stops, it sends pb_instance(running=false), then removes each
 * of its downtimes with actual_end_time and deletion_time set: nothing in the
 * downtime tells this end from a real one. When it starts, it sends
 * pb_instance(running=true), one DOWNTIME_ADD per scheduled downtime, then
 * pb_instance_configuration(loaded=true). A reload only sends loaded=true. */

#include <gtest/gtest.h>
#include <optional>
#include "bbdo/bam/state.hh"
#include "com/centreon/broker/bam/ba_worst.hh"
#include "com/centreon/broker/bam/kpi_service.hh"
#include "com/centreon/broker/bam/service_book.hh"
#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/neb/service_status.hh"
#include "common/log_v2/log_v2.hh"
#include "test-visitor.hh"

using namespace com::centreon::broker;
using com::centreon::common::log_v2::log_v2;

namespace {
constexpr uint32_t ba_host = 10;
constexpr uint32_t ba_service = 100;
constexpr uint32_t svc_host = 1;
constexpr uint32_t svc_service = 1;
/* The instance of the central Engine, which holds the BA virtual services
 * (_Module_BAM_<poller_id>): the poller id of cbd, set in SetUp(). */
uint64_t poller = 0;
constexpr char bam_author[] = "Centreon Broker BAM Module";
constexpr char bam_comment[] =
    "Automatic downtime triggered by BA downtime inheritance";

/* A fixed downtime of instance `instance`, scheduled from `start` to `end`.
 * `actual_start` (0: not started) and `actual_end` (0: running) are what
 * Engine reports. */
std::shared_ptr<neb::pb_downtime> dt(uint64_t id,
                                     uint32_t host_id,
                                     uint32_t service_id,
                                     time_t start,
                                     time_t end,
                                     time_t actual_start,
                                     time_t actual_end = 0,
                                     uint64_t instance = poller,
                                     const char* author = "admin",
                                     const char* comment = "maintenance") {
  auto d = std::make_shared<neb::pb_downtime>();
  auto& o = d->mut_obj();
  o.set_id(id);
  o.set_instance_id(instance);
  o.set_host_id(host_id);
  o.set_service_id(service_id);
  o.set_author(author);
  o.set_comment_data(comment);
  o.set_fixed(true);
  o.set_start_time(start);
  o.set_end_time(end);
  o.set_duration(end - start);
  o.set_started(actual_start != 0);
  o.set_actual_start_time(actual_start ? actual_start : -1);
  o.set_actual_end_time(actual_end ? actual_end : -1);
  o.set_deletion_time(actual_end ? actual_end : -1);
  o.set_cancelled(false);
  return d;
}

std::shared_ptr<neb::pb_instance> instance(bool running,
                                           time_t start_time,
                                           uint64_t id = poller) {
  auto i = std::make_shared<neb::pb_instance>();
  i->mut_obj().set_instance_id(id);
  i->mut_obj().set_running(running);
  i->mut_obj().set_start_time(start_time);
  return i;
}

std::shared_ptr<neb::pb_instance_configuration> loaded(uint64_t id = poller) {
  auto c = std::make_shared<neb::pb_instance_configuration>();
  c->mut_obj().set_loaded(true);
  c->mut_obj().set_poller_id(id);
  return c;
}

std::shared_ptr<neb::service_status> status(uint32_t host_id,
                                            uint32_t service_id,
                                            short state,
                                            time_t last_check) {
  auto ss = std::make_shared<neb::service_status>();
  ss->host_id = host_id;
  ss->service_id = service_id;
  ss->last_hard_state = state;
  ss->current_state = state;
  ss->state_type = 1;
  ss->last_check = last_check;
  return ss;
}
}  // namespace

class BamDowntimeInstances : public ::testing::Test {
 protected:
  std::shared_ptr<spdlog::logger> _logger;
  std::unique_ptr<bam::service_book> _book;
  std::unique_ptr<test_visitor> _visitor;
  std::shared_ptr<bam::ba> _ba;
  std::shared_ptr<bam::kpi_service> _kpi;
  time_t _now;

 public:
  void SetUp() override {
    _logger = log_v2::instance().get(log_v2::BAM);
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    poller = config::applier::state::instance().poller_id();
    _book = std::make_unique<bam::service_book>(_logger);
    _visitor = std::make_unique<test_visitor>("test-visitor");
    _now = time(nullptr);

    /* A worst BA inheriting the downtimes of one critical service KPI. */
    _ba =
        std::make_shared<bam::ba_worst>(1, ba_host, ba_service, true, _logger);
    _ba->set_downtime_behaviour(bam::configuration::ba::dt_inherit);
    _book->listen(ba_host, ba_service, _ba.get());
    _kpi = std::make_shared<bam::kpi_service>(1, 1, svc_host, svc_service,
                                              "service 1", _logger);
    _kpi->set_impact_critical(100);
    _ba->add_impact(_kpi);
    _kpi->add_parent(_ba);
    _book->listen(svc_host, svc_service, _kpi.get());
    _book->update(status(svc_host, svc_service, 2, _now - 1000),
                  _visitor.get());
  }

  void TearDown() override {
    _book->unlisten(svc_host, svc_service, _kpi.get());
    _book->unlisten(ba_host, ba_service, _ba.get());
    config::applier::deinit();
  }

  /* The KPI events, one entry per snapshot. */
  std::vector<test_visitor::test_event> kpi_events() const {
    std::vector<test_visitor::test_event> result;
    for (auto& e : _visitor->queue())
      if (e.typ == test_visitor::test_event::kpi && e.kpi_id == 1)
        result.push_back(e);
    return result;
  }

  /* The inherited downtime events, which monitoring_stream turns into
   * SCHEDULE_SVC_DOWNTIME (in_downtime) or DEL_SVC_DOWNTIME_FULL. */
  std::vector<bool> inherited_events() const {
    std::vector<bool> result;
    for (auto& e : _visitor->queue())
      if (e.typ == test_visitor::test_event::idt)
        result.push_back(e.in_downtime);
    return result;
  }

  /* Engine sets the long downtime 1 (one hour) and the short downtime 2 (ten
   * minutes) on the service of the KPI. */
  void two_downtimes_on_the_service() {
    _book->update(
        dt(1, svc_host, svc_service, _now - 600, _now + 3000, _now - 600),
        _visitor.get());
    _book->update(
        dt(2, svc_host, svc_service, _now - 500, _now + 100, _now - 500),
        _visitor.get());
    ASSERT_TRUE(_kpi->in_downtime());
  }

  /* Engine stops: running=false, then each downtime removed. */
  void engine_stops(time_t at, std::initializer_list<uint64_t> ids) {
    _book->update(instance(false, _now - 2000), _visitor.get());
    for (uint64_t id : ids) {
      time_t end = id == 1 ? _now + 3000 : _now + 100;
      time_t start = id == 1 ? _now - 600 : _now - 500;
      _book->update(dt(id, svc_host, svc_service, start, end, start, at),
                    _visitor.get());
    }
  }

  /* The flexible downtime 2 of the service of the KPI: its window runs from
   * _now - 600 to _now + 3600, it started at _now - 500 for 200 seconds. */
  std::shared_ptr<neb::pb_downtime> flexible_downtime(time_t actual_end) const {
    auto d = dt(2, svc_host, svc_service, _now - 600, _now + 3600, _now - 500,
                actual_end);
    d->mut_obj().set_fixed(false);
    d->mut_obj().set_duration(200);
    return d;
  }
};

/* An Engine restart does not take the KPI out of downtime: the downtimes
 * removed by the stop wait for the re-announcement. */
TEST_F(BamDowntimeInstances, EngineStopKeepsDowntimes) {
  two_downtimes_on_the_service();
  size_t before = kpi_events().size();
  engine_stops(_now, {1, 2});
  EXPECT_TRUE(_kpi->in_downtime())
      << "the removal of the downtimes by the Engine stop ended them";
  EXPECT_EQ(kpi_events().size(), before) << "the Engine stop wrote KPI events";

  _book->update(instance(true, _now + 60), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(dt(2, svc_host, svc_service, _now - 500, _now + 100, 0),
                _visitor.get());
  _book->update(loaded(), _visitor.get());

  EXPECT_TRUE(_kpi->in_downtime());
  for (auto& e : kpi_events())
    EXPECT_TRUE(e.in_downtime || e.start_time < _now - 600)
        << "a KPI event out of downtime was written during the restart";
}

/* A downtime that Engine does not announce again ends at the end of the
 * re-announcement, dated min(its end, start of the new Engine). */
TEST_F(BamDowntimeInstances, UnannouncedDowntimeEndsAtLoaded) {
  _book->update(
      dt(2, svc_host, svc_service, _now - 500, _now - 100, _now - 500),
      _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime());
  engine_stops(_now - 300, {2});

  _book->update(instance(true, _now), _visitor.get());
  _book->update(loaded(), _visitor.get());

  EXPECT_FALSE(_kpi->in_downtime())
      << "a downtime not announced again by Engine is still running";
  auto events = kpi_events();
  ASSERT_FALSE(events.empty());
  EXPECT_FALSE(events.back().in_downtime);
  EXPECT_EQ(events.back().start_time, _now - 100)
      << "the end of the downtime must be dated by its scheduled end";
}

/* An Engine crash sends neither running=false nor removals: at the
 * restart, every known downtime of the instance must be announced again. */
TEST_F(BamDowntimeInstances, EngineCrashUnannouncedDowntimeEnds) {
  two_downtimes_on_the_service();
  _book->update(instance(true, _now), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(loaded(), _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime()) << "downtime 1 was announced again";

  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000,
                   _now - 600, _now + 10),
                _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime())
      << "downtime 2, lost by the crash, still holds the KPI in downtime";
}

/* An Engine reload only sends loaded=true: nothing ends, nothing is set. */
TEST_F(BamDowntimeInstances, EngineReloadChangesNothing) {
  two_downtimes_on_the_service();
  size_t before = _visitor->queue().size();
  _book->update(loaded(), _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime());
  EXPECT_EQ(_visitor->queue().size(), before);
}

/* The restart of another poller does not touch the downtimes of this one. */
TEST_F(BamDowntimeInstances, OtherInstanceRestartIgnored) {
  two_downtimes_on_the_service();
  _book->update(instance(false, _now - 2000, 2), _visitor.get());
  _book->update(instance(true, _now, 2), _visitor.get());
  _book->update(loaded(2), _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime());
  _book->update(dt(2, svc_host, svc_service, _now - 500, _now + 100, _now - 500,
                   _now + 1),
                _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime()) << "downtime 1 was lost";
}

/* An Engine that never comes back: a downtime waiting for its confirmation
 * ends at its scheduled end. */
TEST_F(BamDowntimeInstances, PendingDowntimeEndsAtItsEndWithoutRestart) {
  _book->update(
      dt(2, svc_host, svc_service, _now - 500, _now - 100, _now - 500),
      _visitor.get());
  engine_stops(_now - 300, {2});
  ASSERT_TRUE(_kpi->in_downtime()) << "precondition: waiting for Engine";

  _book->expire_downtimes(_now, _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime());
}

/* A poller gone without running=false: a running downtime whose scheduled
 * end is passed by more than the margin ends too. */
TEST_F(BamDowntimeInstances, RunningDowntimeEndsAfterTheMargin) {
  _book->update(
      dt(2, svc_host, svc_service, _now - 5000, _now - 3600, _now - 5000),
      _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime());
  _book->expire_downtimes(_now, _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime());
}

/* Engine reads in its retention a downtime that BAM ended at its scheduled
 * end: announcing it again must not put the KPI back in downtime. */
TEST_F(BamDowntimeInstances, FinishedDowntimeAnnouncedAgainIgnored) {
  _book->update(instance(true, _now), _visitor.get());
  _book->update(
      dt(2, svc_host, svc_service, _now - 500, _now - 100, _now - 500),
      _visitor.get());
  _book->update(loaded(), _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime());
}

/* D6: at the end of a re-announcement, BAM reconciles the inherited
 * downtime it wants with the BAM downtimes Engine announced again on the BA
 * virtual service. */
TEST_F(BamDowntimeInstances, InheritedDowntimeAnnouncedAgainIsKept) {
  two_downtimes_on_the_service();
  ASSERT_TRUE(_ba->in_downtime());
  _book->update(dt(3, ba_host, ba_service, _now - 590, 4102444799, _now - 590,
                   0, poller, bam_author, bam_comment),
                _visitor.get());
  engine_stops(_now, {1, 2});
  size_t before = inherited_events().size();

  _book->update(instance(true, _now + 60), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(dt(3, ba_host, ba_service, _now - 590, 4102444799, 0, 0, poller,
                   bam_author, bam_comment),
                _visitor.get());
  _book->update(loaded(), _visitor.get());

  EXPECT_TRUE(_ba->in_downtime());
  EXPECT_EQ(inherited_events().size(), before)
      << "BAM set or removed an inherited downtime Engine already had";
}

TEST_F(BamDowntimeInstances, InheritedDowntimeNotAnnouncedIsSetAgain) {
  two_downtimes_on_the_service();
  engine_stops(_now, {1, 2});
  size_t before = inherited_events().size();

  _book->update(instance(true, _now + 60), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(loaded(), _visitor.get());

  auto idt = inherited_events();
  ASSERT_EQ(idt.size(), before + 1)
      << "Engine (old version) did not keep the inherited downtime: BAM "
         "must set it again";
  EXPECT_TRUE(idt.back());
  EXPECT_TRUE(_ba->in_downtime());
}

TEST_F(BamDowntimeInstances, UnwantedInheritedDowntimeAnnouncedIsRemoved) {
  /* The KPI is OK: the BA wants no inherited downtime, but Engine read one
   * in its retention (the removal command was lost while it was stopped). */
  _book->update(status(svc_host, svc_service, 0, _now - 900), _visitor.get());
  _book->update(instance(false, _now - 2000), _visitor.get());
  _book->update(instance(true, _now), _visitor.get());
  _book->update(dt(3, ba_host, ba_service, _now - 590, 4102444799, 0, 0, poller,
                   bam_author, bam_comment),
                _visitor.get());
  _book->update(loaded(), _visitor.get());

  auto idt = inherited_events();
  ASSERT_FALSE(idt.empty());
  EXPECT_FALSE(idt.back()) << "BAM must remove its unwanted downtime";
  EXPECT_FALSE(_ba->in_downtime())
      << "a BAM downtime counted as a downtime set on the BA";
}

/* No inherited downtime command while the instance is stopped or announcing
 * again: the reconciliation at loaded=true takes care of it. */
TEST_F(BamDowntimeInstances, NoInheritedCommandDuringTheWindow) {
  _book->update(instance(false, _now - 2000), _visitor.get());
  _book->update(instance(true, _now), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(
      dt(1, svc_host, svc_service, _now - 600, _now + 3000, _now - 600),
      _visitor.get());
  EXPECT_TRUE(inherited_events().empty())
      << "an inherited downtime command was sent during the window";
  _book->update(loaded(), _visitor.get());
  auto idt = inherited_events();
  ASSERT_EQ(idt.size(), 1u);
  EXPECT_TRUE(idt.back());
}

/* A flexible downtime lasts its duration from its actual start, not until
 * the end of its window: downtime 2 starts at _now - 500 for 200 seconds, in a
 * window ending in one hour. Engine stops while it runs. */
TEST_F(BamDowntimeInstances, PendingFlexibleDowntimeEndsAfterItsDuration) {
  _book->update(flexible_downtime(0), _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime());
  _book->update(instance(false, _now - 2000), _visitor.get());
  _book->update(flexible_downtime(_now - 400), _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime()) << "precondition: waiting for Engine";

  _book->expire_downtimes(_now, _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime())
      << "the flexible downtime was kept until the end of its window";
  auto events = kpi_events();
  ASSERT_FALSE(events.empty());
  EXPECT_FALSE(events.back().in_downtime);
  EXPECT_EQ(events.back().start_time, _now - 300)
      << "the end must be dated by its actual start plus its duration";
}

/* Same downtime, Engine restarts without announcing it again: it ends at its
 * actual start plus its duration, before the start of the new Engine. */
TEST_F(BamDowntimeInstances, UnannouncedFlexibleDowntimeEndsAfterItsDuration) {
  _book->update(flexible_downtime(0), _visitor.get());
  _book->update(instance(false, _now - 2000), _visitor.get());
  _book->update(flexible_downtime(_now - 400), _visitor.get());

  _book->update(instance(true, _now), _visitor.get());
  _book->update(loaded(), _visitor.get());

  EXPECT_FALSE(_kpi->in_downtime());
  auto events = kpi_events();
  ASSERT_FALSE(events.empty());
  EXPECT_FALSE(events.back().in_downtime);
  EXPECT_EQ(events.back().start_time, _now - 300)
      << "the end must be dated by its actual start plus its duration";
}

/* Broker restarts while Engine is stopped: the storage database holds the
 * downtimes removed by the stop as ended, so only the cache tells the new
 * service_book which ones wait for their re-announcement. Downtime 2 ends
 * during the stop, Engine does not announce it again: the KPI, still in
 * downtime from its last event, leaves it at the end of the downtime. */
TEST_F(BamDowntimeInstances, BrokerRestartKeepsDowntimesWaitingForEngine) {
  _book->update(
      dt(2, svc_host, svc_service, _now - 500, _now - 100, _now - 500),
      _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime());
  engine_stops(_now - 300, {2});

  ServicesBookState saved = _book->services_state();
  ASSERT_EQ(saved.instance_size(), 1);
  ASSERT_EQ(saved.instance(0).downtime_size(), 1);
  EXPECT_EQ(saved.instance(0).downtime(0).id(), 2u);
  EXPECT_EQ(saved.instance(0).downtime(0).expected_end(), _now - 100);

  /* The new Broker: its KPI is in downtime from its last event. */
  _book->unlisten(svc_host, svc_service, _kpi.get());
  _book->unlisten(ba_host, ba_service, _ba.get());
  _book = std::make_unique<bam::service_book>(_logger);
  _book->listen(ba_host, ba_service, _ba.get());
  _book->listen(svc_host, svc_service, _kpi.get());
  _book->apply_services_state(saved);
  ASSERT_TRUE(_kpi->in_downtime());

  _book->update(instance(true, _now), _visitor.get());
  _book->update(loaded(), _visitor.get());

  EXPECT_FALSE(_kpi->in_downtime())
      << "the downtime ended during the stop of Engine was lost by the "
         "restart of Broker";
  auto events = kpi_events();
  ASSERT_FALSE(events.empty());
  EXPECT_FALSE(events.back().in_downtime);
  EXPECT_EQ(events.back().start_time, _now - 100)
      << "the end of the downtime must be dated by its scheduled end";
}

/* Same restart, Engine announces the downtime again: it is kept. */
TEST_F(BamDowntimeInstances, BrokerRestartDowntimeAnnouncedAgainIsKept) {
  two_downtimes_on_the_service();
  engine_stops(_now, {1, 2});

  ServicesBookState saved = _book->services_state();
  _book->unlisten(svc_host, svc_service, _kpi.get());
  _book->unlisten(ba_host, ba_service, _ba.get());
  _book = std::make_unique<bam::service_book>(_logger);
  _book->listen(ba_host, ba_service, _ba.get());
  _book->listen(svc_host, svc_service, _kpi.get());
  _book->apply_services_state(saved);

  _book->update(instance(true, _now + 60), _visitor.get());
  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000, 0),
                _visitor.get());
  _book->update(loaded(), _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime()) << "downtime 1 was announced again";

  _book->update(dt(1, svc_host, svc_service, _now - 600, _now + 3000,
                   _now - 600, _now + 120),
                _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime())
      << "downtime 2, not announced again, still holds the KPI in downtime";
}

/* Broker restarts while Engine is stopped, with a downtime set by a user on
 * the BA itself: the new BA takes its own downtime from service_book, empty
 * when it is created, and the storage database holds this downtime as ended.
 * Only the cache restores it, and Engine announces it again. */
TEST_F(BamDowntimeInstances, BrokerRestartKeepsTheOwnDowntimeOfTheBa) {
  _book->update(dt(3, ba_host, ba_service, _now - 500, _now + 3000, _now - 500),
                _visitor.get());
  ASSERT_TRUE(_ba->in_downtime());
  _book->update(instance(false, _now - 2000), _visitor.get());
  _book->update(dt(3, ba_host, ba_service, _now - 500, _now + 3000, _now - 500,
                   _now - 300),
                _visitor.get());
  ASSERT_TRUE(_ba->in_downtime()) << "the downtime waits for Engine";

  ServicesBookState saved = _book->services_state();
  _book->unlisten(svc_host, svc_service, _kpi.get());
  _book->unlisten(ba_host, ba_service, _ba.get());
  _book = std::make_unique<bam::service_book>(_logger);
  _book->listen(ba_host, ba_service, _ba.get());
  _book->listen(svc_host, svc_service, _kpi.get());
  /* As applier::ba::_new_ba() with an empty service_book. */
  _ba->downtime_update(false, 0, nullptr);
  ASSERT_FALSE(_ba->in_downtime());

  _book->apply_services_state(saved);
  EXPECT_TRUE(_ba->in_downtime())
      << "the own downtime of the BA restored from the cache is lost";

  _book->update(instance(true, _now), _visitor.get());
  _book->update(dt(3, ba_host, ba_service, _now - 500, _now + 3000, _now - 500),
                _visitor.get());
  _book->update(loaded(), _visitor.get());
  EXPECT_TRUE(_ba->in_downtime()) << "downtime 3 was announced again";
}

/* The downtimes with a scheduled end are indexed by it: an end sent by
 * Engine removes the downtime from the index, and expire_downtimes() only
 * ends the downtimes whose end is passed. */
TEST_F(BamDowntimeInstances, EndIndexFollowsTheDowntimes) {
  two_downtimes_on_the_service();
  ASSERT_EQ(_book->indexed_downtimes_count(), 2u);
  ASSERT_EQ(_book->downtimes_count(), 2u);

  _book->update(dt(2, svc_host, svc_service, _now - 500, _now + 100, _now - 500,
                   _now + 1),
                _visitor.get());
  EXPECT_EQ(_book->indexed_downtimes_count(), 1u)
      << "a downtime ended by Engine stays in the index";
  EXPECT_EQ(_book->downtimes_count(), 1u);

  size_t before = kpi_events().size();
  _book->expire_downtimes(_now + 200, _visitor.get());
  EXPECT_TRUE(_kpi->in_downtime())
      << "downtime 2, ended by Engine, was ended again by the expiration";
  EXPECT_EQ(kpi_events().size(), before);

  _book->expire_downtimes(_now + 3000 + 600, _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime());
  EXPECT_EQ(_book->indexed_downtimes_count(), 0u);
  EXPECT_EQ(_book->downtimes_count(), 0u);
}

/* purge() removes the downtimes of the services nobody listens to any more
 * from the index too. */
TEST_F(BamDowntimeInstances, PurgeRemovesIndexedDowntimes) {
  two_downtimes_on_the_service();
  _book->unlisten(svc_host, svc_service, _kpi.get());
  EXPECT_EQ(_book->indexed_downtimes_count(), 2u)
      << "unlisten() must keep the downtimes until purge()";
  _book->purge();
  EXPECT_EQ(_book->indexed_downtimes_count(), 0u);
  EXPECT_EQ(_book->downtimes_count(), 0u);
  _book->expire_downtimes(_now + 3000 + 600, _visitor.get());
}

/* A downtime restored from the cache replaces a known one: the index follows
 * its new scheduled end. */
TEST_F(BamDowntimeInstances, CacheRestoreReindexesTheDowntime) {
  _book->update(
      dt(2, svc_host, svc_service, _now - 500, _now + 1000, _now - 500),
      _visitor.get());
  ASSERT_TRUE(_kpi->in_downtime());

  ServicesBookState state;
  auto* inst = state.add_instance();
  inst->set_instance_id(poller);
  inst->set_state(1);  // stopped
  inst->set_start_time(_now - 2000);
  auto* d = inst->add_downtime();
  d->set_host_id(svc_host);
  d->set_service_id(svc_service);
  d->set_id(2);
  d->set_expected_end(_now - 50);
  _book->apply_services_state(state);
  EXPECT_EQ(_book->indexed_downtimes_count(), 1u);
  EXPECT_EQ(_book->downtimes_count(), 1u);

  _book->expire_downtimes(_now, _visitor.get());
  EXPECT_FALSE(_kpi->in_downtime())
      << "the index kept the scheduled end the cache replaced";
  EXPECT_EQ(_book->indexed_downtimes_count(), 0u);
}
