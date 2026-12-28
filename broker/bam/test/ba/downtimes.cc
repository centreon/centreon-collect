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

/* Downtimes of BAs and of their service KPIs: several downtimes
 * at once on the same service, a downtime set on the BA together with its
 * inherited downtime, BAM reloads, and the dates of the BA events. The
 * downtimes are given to the service_book, as monitoring_stream does. */
#include <gtest/gtest.h>
#include <optional>
#include "bbdo/bam/state.hh"
#include "com/centreon/broker/bam/ba_worst.hh"
#include "com/centreon/broker/bam/configuration/applier/state.hh"
#include "com/centreon/broker/bam/kpi_service.hh"
#include "com/centreon/broker/bam/service_book.hh"
#include "com/centreon/broker/bbdo2_to_bbdo3.hh"
#include "com/centreon/broker/config/applier/broker_state.hh"
#include "com/centreon/broker/config/applier/init.hh"
#include "com/centreon/broker/config/applier/state.hh"
#include "com/centreon/broker/neb/downtime.hh"
#include "com/centreon/broker/neb/internal.hh"
#include "com/centreon/broker/neb/service_status.hh"
#include "common/log_v2/log_v2.hh"
#include "test-visitor.hh"

using namespace com::centreon::broker;

namespace {
/* The BA virtual service and the service of its KPI. */
constexpr uint32_t ba_host = 10;
constexpr uint32_t ba_service = 100;
constexpr uint32_t svc_host = 1;
constexpr uint32_t svc_service = 1;

/* A protobuf downtime: started at `start` (not started when 0), ended at
 * `end` (running when 0). An end is sent as Engine sends it: actual_end_time
 * and deletion_time set. */
std::shared_ptr<neb::pb_downtime> pb_dt(uint64_t id,
                                        uint32_t host_id,
                                        uint32_t service_id,
                                        time_t start,
                                        time_t end = 0) {
  auto dt = std::make_shared<neb::pb_downtime>();
  auto& o = dt->mut_obj();
  o.set_id(id);
  o.set_instance_id(1);
  o.set_host_id(host_id);
  o.set_service_id(service_id);
  o.set_started(start != 0);
  o.set_actual_start_time(start ? start : -1);
  o.set_actual_end_time(end ? end : -1);
  o.set_deletion_time(end ? end : -1);
  o.set_cancelled(false);
  return dt;
}

/* The same downtime in BBDO 2, converted as monitoring_stream does before
 * giving it to the service_book. */
std::shared_ptr<neb::pb_downtime> legacy_dt(uint32_t id,
                                            uint32_t host_id,
                                            uint32_t service_id,
                                            time_t start,
                                            time_t end = 0) {
  auto dt = std::make_shared<neb::downtime>();
  dt->internal_id = id;
  dt->poller_id = 1;
  dt->host_id = host_id;
  dt->service_id = service_id;
  dt->was_started = start != 0;
  dt->was_cancelled = false;
  if (start)
    dt->actual_start_time = start;
  if (end) {
    dt->actual_end_time = end;
    dt->deletion_time = end;
  }
  return std::static_pointer_cast<neb::pb_downtime>(bbdo2_to_bbdo3(dt));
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

class BamDowntimes : public ::testing::Test {
 protected:
  std::shared_ptr<spdlog::logger> _logger;
  std::unique_ptr<bam::service_book> _book;
  std::unique_ptr<test_visitor> _visitor;
  std::shared_ptr<bam::ba> _ba;
  std::shared_ptr<bam::kpi_service> _kpi;

 public:
  void SetUp() override {
    _logger = log_v2::instance().get(log_v2::BAM);
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    _book = std::make_unique<bam::service_book>(_logger);
    _visitor = std::make_unique<test_visitor>("test-visitor");
  }

  void TearDown() override {
    if (_kpi)
      _book->unlisten(svc_host, svc_service, _kpi.get());
    if (_ba)
      _book->unlisten(ba_host, ba_service, _ba.get());
    config::applier::deinit();
  }

  /* A worst BA on one service KPI, listening to its virtual service, as the
   * BA applier sets it up. */
  void make_ba(bam::configuration::ba::downtime_behaviour behaviour) {
    _ba =
        std::make_shared<bam::ba_worst>(1, ba_host, ba_service, true, _logger);
    _ba->set_level_critical(0);
    _ba->set_level_warning(0);
    _ba->set_downtime_behaviour(behaviour);
    _book->listen(ba_host, ba_service, _ba.get());

    _kpi = std::make_shared<bam::kpi_service>(1, 1, svc_host, svc_service,
                                              "service 1", _logger);
    _kpi->set_impact_critical(100);
    _kpi->set_impact_warning(50);
    _ba->add_impact(_kpi);
    _kpi->add_parent(_ba);
    _book->listen(svc_host, svc_service, _kpi.get());
  }

  /* The BA events written to the visitor, one entry per snapshot. */
  std::vector<test_visitor::test_event> ba_events() const {
    std::vector<test_visitor::test_event> result;
    for (auto& e : _visitor->queue())
      if (e.typ == test_visitor::test_event::ba)
        result.push_back(e);
    return result;
  }
};

/* D1: the BA keeps one boolean for the downtimes of its virtual service. When
 * a short downtime ends during a long one, the BA leaves downtime. */
TEST_F(BamDowntimes, BaOverlappingOwnDowntimesPb) {
  make_ba(bam::configuration::ba::dt_inherit);
  time_t now = time(nullptr);
  _book->update(status(svc_host, svc_service, 2, now - 100), _visitor.get());

  _book->update(pb_dt(1, ba_host, ba_service, now - 50), _visitor.get());
  ASSERT_TRUE(_ba->in_downtime()) << "precondition: the long downtime started";
  _book->update(pb_dt(2, ba_host, ba_service, now - 40), _visitor.get());
  _book->update(pb_dt(2, ba_host, ba_service, now - 40, now - 10),
                _visitor.get());

  EXPECT_TRUE(_ba->in_downtime())
      << "the end of the short downtime made the BA leave its long downtime";
}

TEST_F(BamDowntimes, BaOverlappingOwnDowntimes) {
  make_ba(bam::configuration::ba::dt_inherit);
  time_t now = time(nullptr);
  _book->update(status(svc_host, svc_service, 2, now - 100), _visitor.get());

  _book->update(legacy_dt(1, ba_host, ba_service, now - 50), _visitor.get());
  ASSERT_TRUE(_ba->in_downtime()) << "precondition: the long downtime started";
  _book->update(legacy_dt(2, ba_host, ba_service, now - 40), _visitor.get());
  _book->update(legacy_dt(2, ba_host, ba_service, now - 40, now - 10),
                _visitor.get());

  EXPECT_TRUE(_ba->in_downtime())
      << "the end of the short downtime made the BA leave its long downtime";
}

/* D2: the inherited downtime and a downtime set on the BA share the same
 * boolean. When the KPI becomes OK, the inherited downtime ends and the BA
 * leaves downtime although its own downtime runs. */
TEST_F(BamDowntimes, BaOwnDowntimeOutlivesInheritedOne) {
  make_ba(bam::configuration::ba::dt_inherit);
  time_t now = time(nullptr);
  _book->update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  _book->update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_ba->in_downtime()) << "precondition: inherited downtime";

  _book->update(pb_dt(2, ba_host, ba_service, now - 80), _visitor.get());
  _book->update(status(svc_host, svc_service, 0, now - 20), _visitor.get());
  ASSERT_EQ(_ba->get_state_hard(), bam::state_ok) << "precondition: BA OK";

  EXPECT_TRUE(_ba->in_downtime())
      << "the end of the inherited downtime ended the downtime set on the BA";
}

/* D2, other way round: the downtime set on the BA ends while the inherited
 * downtime goes on. */
TEST_F(BamDowntimes, BaInheritedDowntimeOutlivesOwnOne) {
  make_ba(bam::configuration::ba::dt_inherit);
  time_t now = time(nullptr);
  _book->update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  _book->update(pb_dt(1, ba_host, ba_service, now - 90), _visitor.get());
  _book->update(pb_dt(2, svc_host, svc_service, now - 80), _visitor.get());
  ASSERT_TRUE(_ba->in_downtime());

  _book->update(pb_dt(1, ba_host, ba_service, now - 90, now - 20),
                _visitor.get());

  EXPECT_TRUE(_ba->in_downtime())
      << "the end of the downtime set on the BA ended its inherited downtime";
}

/* D7: a downtime set on the BA does not move the date of the BA events: the
 * new event starts at the date of the last KPI change, the start of the
 * current event. The reporting finds its events by (ba_id, start_time) and
 * overwrites the event in downtime with the one out of downtime. */
TEST_F(BamDowntimes, BaDowntimeEventsAreDatedByTheDowntime) {
  make_ba(bam::configuration::ba::dt_ignore);
  time_t now = time(nullptr);
  /* The KPI dates its change by the current time: the downtime comes
   * after it, as in real life. */
  _book->update(status(svc_host, svc_service, 2, now), _visitor.get());

  _book->update(pb_dt(1, ba_host, ba_service, now + 10), _visitor.get());
  _book->update(pb_dt(1, ba_host, ba_service, now + 10, now + 40),
                _visitor.get());

  /* Opened events, in order: each start_time appears once per event. */
  std::vector<test_visitor::test_event> opened;
  for (auto& e : ba_events())
    if (e.end_time == -1 || e.end_time == 0)
      opened.push_back(e);
  ASSERT_GE(opened.size(), 3u) << "expected: critical, in downtime, after it";
  const auto& in_dt = opened[opened.size() - 2];
  const auto& after = opened.back();
  EXPECT_TRUE(in_dt.in_downtime);
  EXPECT_EQ(in_dt.start_time, now + 10)
      << "the BA event in downtime must start with the downtime";
  EXPECT_FALSE(after.in_downtime);
  EXPECT_EQ(after.start_time, now + 40)
      << "the BA event after the downtime must start at its end";
}

/* D5: a BAM reload (applier::state::apply) recreates a KPI whose
 * configuration only differs by its current state, read again from the
 * database. The recreated KPI loses its running downtimes. (A BA is modified
 * in place, never recreated: applier::ba keeps its object.) */
class BamDowntimesReload : public ::testing::Test {
 protected:
  std::shared_ptr<spdlog::logger> _logger;
  std::unique_ptr<bam::configuration::applier::state> _applier;
  std::unique_ptr<test_visitor> _visitor;

 public:
  void SetUp() override {
    _logger = log_v2::instance().get(log_v2::BAM);
    config::applier::init<config::applier::broker_state>(0, "test_broker", 0);
    _applier = std::make_unique<bam::configuration::applier::state>(_logger);
    _visitor = std::make_unique<test_visitor>("test-visitor");
  }

  void TearDown() override {
    _applier.reset();
    config::applier::deinit();
  }

  /* A worst BA with one service KPI, inheriting its downtimes unless told
   * otherwise. `kpi_status`, and `kpi_downtimed` stand for the current state
   * the reader finds in the database. */
  std::unique_ptr<bam::configuration::state> make_state(
      short kpi_status,
      bool kpi_downtimed,
      bam::configuration::ba::downtime_behaviour dt_behaviour =
          bam::configuration::ba::dt_inherit) {
    auto s = std::make_unique<bam::configuration::state>(_logger);
    bam::configuration::ba ba_cfg(1, "ba_1", "_Module_BAM_1",
                                  bam::configuration::ba::state_source_worst, 0,
                                  0, dt_behaviour);
    ba_cfg.set_host_id(ba_host);
    ba_cfg.set_service_id(ba_service);
    s->get_bas().insert({1, ba_cfg});
    bam::configuration::kpi kpi_cfg(1, 1, svc_host, svc_service, 1, 0, 0, 0,
                                    kpi_status, kpi_downtimed, false, false,
                                    false, 50, 100, 0, "service 1");
    s->get_kpis().insert({1, kpi_cfg});
    return s;
  }

  /* Two chained BAs: BA 1 ('worst', parent) has BA 2 as its only KPI, BA 2
   * has the service as its only KPI, which removes 50 points when critical
   * (useful when BA 2 is of type 'impact'). */
  std::unique_ptr<bam::configuration::state> make_chain(
      bam::configuration::ba::downtime_behaviour parent_dt,
      bam::configuration::ba::state_source child_source,
      bam::configuration::ba::downtime_behaviour child_dt,
      double child_warning = 0,
      double child_critical = 0) {
    auto s = std::make_unique<bam::configuration::state>(_logger);
    bam::configuration::ba parent(1, "ba_1", "_Module_BAM_1",
                                  bam::configuration::ba::state_source_worst, 0,
                                  0, parent_dt);
    parent.set_host_id(ba_host);
    parent.set_service_id(ba_service);
    s->get_bas().insert({1, parent});
    bam::configuration::ba child(2, "ba_2", "_Module_BAM_1", child_source,
                                 child_warning, child_critical, child_dt);
    child.set_host_id(ba_host);
    child.set_service_id(ba_service + 1);
    s->get_bas().insert({2, child});
    s->get_kpis().insert(
        {1, bam::configuration::kpi(1, 1, svc_host, svc_service, 2, 0, 0, 0, 0,
                                    false, false, false, false, 0, 50, 0,
                                    "service 1")});
    s->get_kpis().insert(
        {2, bam::configuration::kpi(2, 1, 0, 0, 1, 2, 0, 0, 0, false, false,
                                    false, false, 0, 100, 0, "ba 2")});
    return s;
  }

  /* An 'impact' BA with one service KPI removing 30 points when critical:
   * OK at 100, WARNING at 70, CRITICAL at 40 (levels 80 and 60). */
  std::unique_ptr<bam::configuration::state> make_impact(
      bam::configuration::ba::downtime_behaviour dt_behaviour) {
    auto s = std::make_unique<bam::configuration::state>(_logger);
    bam::configuration::ba ba_cfg(1, "ba_1", "_Module_BAM_1",
                                  bam::configuration::ba::state_source_impact,
                                  80, 60, dt_behaviour);
    ba_cfg.set_host_id(ba_host);
    ba_cfg.set_service_id(ba_service);
    s->get_bas().insert({1, ba_cfg});
    s->get_kpis().insert(
        {1, bam::configuration::kpi(1, 1, svc_host, svc_service, 1, 0, 0, 0, 0,
                                    false, false, false, false, 0, 30, 0,
                                    "service 1")});
    return s;
  }

  /* The inherited downtime commands for `ba_id` written to the visitor since
   * the event `from`: true to set it, false to remove it. */
  std::vector<bool> idt_commands(uint32_t ba_id, size_t from) const {
    std::vector<bool> retval;
    const auto& events = _visitor->queue();
    for (size_t i = from; i < events.size(); ++i)
      if (events[i].typ == test_visitor::test_event::idt &&
          events[i].ba_id == ba_id)
        retval.push_back(events[i].in_downtime);
    return retval;
  }
};

TEST_F(BamDowntimesReload, ReloadKeepsKpiDowntimes) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  book.update(pb_dt(2, svc_host, svc_service, now - 80), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  /* Reload: the database now holds the KPI critical and in downtime. */
  size_t before_reload = _visitor->queue().size();
  _applier->apply(*make_state(2, true));
  book.update(pb_dt(2, svc_host, svc_service, now - 80, now - 10),
              _visitor.get());

  /* The long downtime goes on: no KPI event out of downtime is written after
   * the reload (on develop, the recreated KPI wrote one), and the BA stays in
   * downtime. */
  const auto& events = _visitor->queue();
  for (size_t i = before_reload; i < events.size(); ++i)
    EXPECT_FALSE(events[i].typ == test_visitor::test_event::kpi &&
                 !events[i].in_downtime)
        << "the reload recreated the KPI and lost its long downtime";
  EXPECT_TRUE(_applier->find_ba(1)->in_downtime());
}

/* A reload keeps the BAs: a BA set to inherit the downtimes of its KPIs takes
 * the new behaviour at once, without a restart of Broker (e2e "Inherit downtime
 * with two chained BA"). Before, it kept ignoring downtimes. */
TEST_F(BamDowntimesReload, ReloadStartsInheritingDowntimes) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false, bam::configuration::ba::dt_ignore));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  ASSERT_FALSE(_applier->find_ba(1)->in_downtime()) << "precondition";

  /* Reload, as monitoring_stream::update() does it (with a visitor for the
   * modified BAs), then a downtime on the KPI. */
  _applier->reload(*make_state(2, false), *_visitor);
  size_t before_downtime = _visitor->queue().size();
  book.update(pb_dt(1, svc_host, svc_service, now - 10), _visitor.get());

  EXPECT_TRUE(_applier->find_ba(1)->in_downtime())
      << "the BA should inherit the downtime of its KPI after the reload";
  const auto& events = _visitor->queue();
  bool command = false;
  for (size_t i = before_downtime; i < events.size(); ++i)
    command = command || (events[i].typ == test_visitor::test_event::idt &&
                          events[i].in_downtime);
  EXPECT_TRUE(command)
      << "Engine should be asked to set the inherited downtime";
}

/* A BA set to inherit downtimes while its KPI is already in downtime inherits
 * the downtime at the reload, not at the next change of the KPI. */
TEST_F(BamDowntimesReload, ReloadInheritsARunningDowntime) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false, bam::configuration::ba::dt_ignore));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_FALSE(_applier->find_ba(1)->in_downtime()) << "precondition";

  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_state(2, true), *_visitor);

  EXPECT_TRUE(_applier->find_ba(1)->in_downtime());
  const auto& events = _visitor->queue();
  bool command = false;
  for (size_t i = before_reload; i < events.size(); ++i)
    command = command || (events[i].typ == test_visitor::test_event::idt &&
                          events[i].in_downtime);
  EXPECT_TRUE(command)
      << "Engine should be asked to set the inherited downtime";
}

/* A BA no longer inheriting downtimes loses its inherited downtime at the
 * reload, and Engine is asked to remove it. */
TEST_F(BamDowntimesReload, ReloadStopsInheritingDowntimes) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_state(2, true, bam::configuration::ba::dt_ignore),
                   *_visitor);

  EXPECT_FALSE(_applier->find_ba(1)->in_downtime())
      << "the BA should lose its inherited downtime after the reload";
  const auto& events = _visitor->queue();
  bool command = false;
  for (size_t i = before_reload; i < events.size(); ++i)
    command = command || (events[i].typ == test_visitor::test_event::idt &&
                          !events[i].in_downtime);
  EXPECT_TRUE(command)
      << "Engine should be asked to remove the inherited downtime";
}

/* A change of levels makes a running BA change state: its parent publishes
 * its new state at the reload, not at the next change of a KPI, in an event
 * that starts at the reload. */
TEST_F(BamDowntimesReload, ReloadOfLevelsUpdatesTheParentBa) {
  time_t now = time(nullptr);
  /* Level 50 of BA 2 is below its critical level 70. */
  _applier->apply(*make_chain(bam::configuration::ba::dt_ignore,
                              bam::configuration::ba::state_source_impact,
                              bam::configuration::ba::dt_ignore, 80, 70));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  ASSERT_EQ(_applier->find_ba(2)->get_state_hard(), bam::state_critical)
      << "precondition";
  ASSERT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_critical)
      << "precondition";

  /* Reload: level 50 is now above the warning level 40. */
  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_chain(bam::configuration::ba::dt_ignore,
                               bam::configuration::ba::state_source_impact,
                               bam::configuration::ba::dt_ignore, 40, 30),
                   *_visitor);

  EXPECT_EQ(_applier->find_ba(2)->get_state_hard(), bam::state_ok);
  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_ok)
      << "the parent BA should follow the new state of its KPI BA";
  bool parent_ok_event = false;
  const auto& events = _visitor->queue();
  for (size_t i = before_reload; i < events.size(); ++i)
    if (events[i].typ == test_visitor::test_event::ba && events[i].ba_id == 1 &&
        events[i].status == 0 && events[i].end_time == -1) {
      parent_ok_event = true;
      EXPECT_GE(events[i].start_time, now)
          << "the new event of the parent BA should start at the reload";
    }
  EXPECT_TRUE(parent_ok_event)
      << "the parent BA should publish its new state at the reload";
}

/* Scenario A of the review of MON-219701: BA 2 is in inherited downtime, its
 * parent BA 1 starts inheriting at the reload. The KPIs attached again during
 * the reload already compute BA 1 in downtime, silently: Engine must still be
 * asked to set its downtime, once. */
TEST_F(BamDowntimesReload, ReloadParentInheritsTheDowntimeOfItsChildBa) {
  time_t now = time(nullptr);
  _applier->apply(*make_chain(bam::configuration::ba::dt_ignore,
                              bam::configuration::ba::state_source_worst,
                              bam::configuration::ba::dt_inherit));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(2)->in_downtime()) << "precondition";
  ASSERT_FALSE(_applier->find_ba(1)->in_downtime()) << "precondition";

  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_chain(bam::configuration::ba::dt_inherit,
                               bam::configuration::ba::state_source_worst,
                               bam::configuration::ba::dt_inherit),
                   *_visitor);

  EXPECT_TRUE(_applier->find_ba(1)->in_downtime());
  EXPECT_EQ(idt_commands(1, before_reload), std::vector<bool>{true})
      << "Engine should be asked once to set the inherited downtime of BA 1";
  EXPECT_TRUE(idt_commands(2, before_reload).empty())
      << "BA 2 keeps its inherited downtime, Engine already has it";
}

/* Scenario B of the review of MON-219701: BA 1 inherits the downtime of BA 2,
 * critical and in inherited downtime; new levels make BA 2 OK at the reload.
 * Both BAs lose their inherited downtime, and Engine is asked to remove them:
 * the KPIs attached again during the reload removed them silently. */
TEST_F(BamDowntimesReload, ReloadRemovesTheInheritedDowntimeOfTheParentBa) {
  time_t now = time(nullptr);
  _applier->apply(*make_chain(bam::configuration::ba::dt_inherit,
                              bam::configuration::ba::state_source_impact,
                              bam::configuration::ba::dt_inherit, 80, 70));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(2)->in_downtime()) << "precondition";
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_chain(bam::configuration::ba::dt_inherit,
                               bam::configuration::ba::state_source_impact,
                               bam::configuration::ba::dt_inherit, 40, 30),
                   *_visitor);

  EXPECT_FALSE(_applier->find_ba(2)->in_downtime());
  EXPECT_FALSE(_applier->find_ba(1)->in_downtime());
  EXPECT_EQ(idt_commands(1, before_reload), std::vector<bool>{false})
      << "Engine should be asked to remove the inherited downtime of BA 1";
  EXPECT_EQ(idt_commands(2, before_reload), std::vector<bool>{false})
      << "Engine should be asked to remove the inherited downtime of BA 2";
}

/* A 'worst' BA ignoring the KPIs in downtime is OK with its only KPI critical
 * and in downtime. Set to inherit downtimes, it is critical at once, and
 * inherits the downtime: its computed state is not the one of the old
 * behaviour. */
TEST_F(BamDowntimesReload, ReloadFromIgnoreKpiComputesTheWorstBaAgain) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false, bam::configuration::ba::dt_ignore_kpi));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_ok)
      << "precondition";

  size_t before_reload = _visitor->queue().size();
  _applier->reload(*make_state(2, true), *_visitor);

  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_critical);
  EXPECT_TRUE(_applier->find_ba(1)->in_downtime());
  EXPECT_EQ(idt_commands(1, before_reload), std::vector<bool>{true});
}

/* An 'impact' BA computes its level by differences. Its KPI, critical and in
 * downtime, was applied while the BA ignored the KPIs in downtime: the
 * reload must apply it again with the new behaviour, or the end of the
 * downtime would remove its points twice (level 40, CRITICAL). */
TEST_F(BamDowntimesReload, ReloadToIgnoreKpiComputesTheImpactBaAgain) {
  time_t now = time(nullptr);
  _applier->apply(*make_impact(bam::configuration::ba::dt_ignore));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_warning)
      << "precondition: level 70";

  _applier->reload(*make_impact(bam::configuration::ba::dt_ignore_kpi),
                   *_visitor);
  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_ok)
      << "the KPI in downtime is now ignored: level 100";

  book.update(pb_dt(1, svc_host, svc_service, now - 90, now - 10),
              _visitor.get());
  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_warning)
      << "the end of the downtime removes the 30 points once: level 70";
}

/* The other way: the KPI was ignored, its points were never removed. */
TEST_F(BamDowntimesReload, ReloadFromIgnoreKpiComputesTheImpactBaAgain) {
  time_t now = time(nullptr);
  _applier->apply(*make_impact(bam::configuration::ba::dt_ignore_kpi));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_ok)
      << "precondition: level 100";

  _applier->reload(*make_impact(bam::configuration::ba::dt_ignore), *_visitor);
  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_warning)
      << "the KPI in downtime is no longer ignored: level 70";

  book.update(pb_dt(1, svc_host, svc_service, now - 90, now - 10),
              _visitor.get());
  EXPECT_EQ(_applier->find_ba(1)->get_state_hard(), bam::state_warning)
      << "level 70 after the end of the downtime";
}

/* A BA whose type changes is created again, with the same id, from its last
 * event in mod_bam: in downtime. Engine already has its inherited downtime, it
 * must not be asked to set a second one. And the downtime of the event, that
 * came from the inheritance, must not be taken as set on the BA: the BA leaves
 * downtime with its KPI. */
TEST_F(BamDowntimesReload, ReloadOfTheTypeOfABaSetsNoSecondDowntime) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  /* The new configuration, with the event the reader finds in mod_bam. */
  auto s = make_state(2, true);
  bam::configuration::ba best(1, "ba_1", "_Module_BAM_1",
                              bam::configuration::ba::state_source_best, 0, 0,
                              bam::configuration::ba::dt_inherit);
  best.set_host_id(ba_host);
  best.set_service_id(ba_service);
  bam::pb_ba_event opened;
  opened.mut_obj().set_ba_id(1);
  opened.mut_obj().set_start_time(now - 90);
  opened.mut_obj().set_status(com::centreon::broker::State::CRITICAL);
  opened.mut_obj().set_in_downtime(true);
  best.set_opened_event(opened);
  s->get_bas()[1] = best;
  size_t before_reload = _visitor->queue().size();
  _applier->reload(*s, *_visitor);

  EXPECT_EQ(_applier->find_ba(1)->get_state_source(),
            bam::configuration::ba::state_source_best)
      << "the BA should be created again";
  EXPECT_TRUE(_applier->find_ba(1)->in_downtime());
  EXPECT_TRUE(idt_commands(1, before_reload).empty())
      << "Engine already has the inherited downtime of the BA";

  /* The downtime of the KPI ends. */
  size_t before_end = _visitor->queue().size();
  book.update(pb_dt(1, svc_host, svc_service, now - 90, now - 10),
              _visitor.get());
  EXPECT_FALSE(_applier->find_ba(1)->in_downtime())
      << "the BA should leave downtime with its KPI";
  EXPECT_EQ(idt_commands(1, before_end), std::vector<bool>{false});
}

/* The same BA created again, while a downtime set by a user on its virtual
 * service runs: the BA stays in downtime after the end of the downtime of its
 * KPI. */
TEST_F(BamDowntimesReload, ReloadOfTheTypeOfABaKeepsItsOwnDowntime) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  book.update(pb_dt(2, ba_host, ba_service, now - 80), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  auto s = make_state(2, true);
  bam::configuration::ba best(1, "ba_1", "_Module_BAM_1",
                              bam::configuration::ba::state_source_best, 0, 0,
                              bam::configuration::ba::dt_inherit);
  best.set_host_id(ba_host);
  best.set_service_id(ba_service);
  bam::pb_ba_event opened;
  opened.mut_obj().set_ba_id(1);
  opened.mut_obj().set_start_time(now - 90);
  opened.mut_obj().set_status(com::centreon::broker::State::CRITICAL);
  opened.mut_obj().set_in_downtime(true);
  best.set_opened_event(opened);
  s->get_bas()[1] = best;
  _applier->reload(*s, *_visitor);

  book.update(pb_dt(1, svc_host, svc_service, now - 90, now - 10),
              _visitor.get());
  EXPECT_TRUE(_applier->find_ba(1)->in_downtime())
      << "the downtime set on the BA still runs";
}

/* The central Engine is stopped: the inherited downtime commands are
 * suspended until it announces its downtimes again. A BA created by a reload
 * meanwhile is suspended too. */
TEST_F(BamDowntimesReload, ReloadWhileEngineIsStoppedSendsNoCommand) {
  time_t now = time(nullptr);
  _applier->apply(*make_state(0, false));
  auto& book = _applier->book_service();
  book.update(status(svc_host, svc_service, 2, now - 100), _visitor.get());
  book.update(pb_dt(1, svc_host, svc_service, now - 90), _visitor.get());
  ASSERT_TRUE(_applier->find_ba(1)->in_downtime()) << "precondition";

  auto stopped = std::make_shared<neb::pb_instance>();
  stopped->mut_obj().set_instance_id(
      config::applier::state::instance().poller_id());
  stopped->mut_obj().set_running(false);
  book.update(stopped, _visitor.get());

  /* Reload: a new BA 2, inheriting the downtimes of another service. */
  auto s = make_state(2, true);
  bam::configuration::ba other(2, "ba_2", "_Module_BAM_1",
                               bam::configuration::ba::state_source_worst, 0, 0,
                               bam::configuration::ba::dt_inherit);
  other.set_host_id(ba_host);
  other.set_service_id(ba_service + 1);
  s->get_bas().insert({2, other});
  s->get_kpis().insert(
      {2, bam::configuration::kpi(2, 1, svc_host, svc_service + 1, 2, 0, 0, 0,
                                  0, false, false, false, false, 50, 100, 0,
                                  "service 2")});
  size_t before_reload = _visitor->queue().size();
  _applier->reload(*s, *_visitor);
  /* Its service becomes critical and enters downtime. */
  book.update(status(svc_host, svc_service + 1, 2, now - 5), _visitor.get());
  book.update(pb_dt(3, svc_host, svc_service + 1, now - 4), _visitor.get());

  EXPECT_TRUE(_applier->find_ba(2)->in_downtime());
  EXPECT_TRUE(idt_commands(2, before_reload).empty())
      << "no command while the central Engine is stopped";
}
