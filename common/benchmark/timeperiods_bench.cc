/**
 * Copyright 2026 Centreon (https://www.centreon.com/)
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

/* Micro-benchmarks of the timeperiod computations, as each consumer calls
 * them:
 *  - Engine: common::timeperiods::timeperiod built from the protobuf
 *    configuration and resolved, as the timeperiod applier does (BM_engine_*);
 *  - the agent: common/timeperiod_utils on the protobuf configuration
 *    (BM_agent_*);
 *  - BAM: common::timeperiods::timeperiod built from the text BAM reads from
 *    its database, as reporting_stream does (BM_bam_*).
 * Every scenario is built the same way for all consumers, so that its name
 * keeps the same meaning when the implementation changes and two binaries
 * can be compared scenario by scenario.
 *
 * Reference instants are fixed and in the future: the Engine path raises a
 * past instant to the current time, which would measure the clock of the
 * machine instead of the computation. */

#include <benchmark/benchmark.h>

#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include <absl/container/flat_hash_map.h>

#include "com/centreon/common/check_timeperiod.hh"
#include "common/engine_conf/timeperiod_helper.hh"
#include "common/log_v2/log_v2.hh"
#include "common/timeperiods/timeperiod.hh"
#include "common/timeperiods/timezone.hh"

namespace cfg = com::centreon::engine::configuration;
namespace ctp = com::centreon::common::timeperiods;

namespace {

constexpr uint64_t k_day = 86400;
constexpr uint64_t k_9h = 9 * 3600;
constexpr uint64_t k_17h = 17 * 3600;

/* Europe/Paris instants. 2035-01-01 is a Monday; 2035-03-25 is the last
 * Sunday of March, when summer time starts. */
constexpr time_t k_wed_noon = 2051434800;        // 2035-01-03 12:00, Wednesday
constexpr time_t k_sat_evening = 2051722800;     // 2035-01-06 20:00, Saturday
constexpr time_t k_sat_before_dst = 2058375600;  // 2035-03-24 20:00, Saturday
constexpr time_t k_jan_start = 2051218800;       // 2035-01-01 00:00
constexpr time_t k_feb_start = 2053897200;       // 2035-02-01 00:00

/* Expected results. */
constexpr time_t k_mon_morning = 2051856000;    // 2035-01-08 09:00
constexpr time_t k_mon_after_dst = 2058505200;  // 2035-03-26 09:00, CEST
constexpr time_t k_third_monday = 2052460800;   // 2035-01-15 09:00
constexpr time_t k_thu_morning = 2051510400;    // 2035-01-04 09:00
constexpr time_t k_sunday = 2051737200;         // 2035-01-07 00:00
constexpr uint32_t k_jan_24x7 = 31 * 86400;
constexpr uint32_t k_jan_workhours = 23 * 8 * 3600;       // 23 weekdays
constexpr uint32_t k_jan_workhours_excl = 18 * 8 * 3600;  // minus 5 Wednesdays

/* Number of timeperiods known by the agent in BM_agent_*: a poller usually
 * defines a few dozen. */
constexpr int k_agent_periods = 50;

/* A scenario first checks the result it measures. A wrong result is still
 * measured, so that both implementations have a figure, but its line carries
 * a WRONG label: a faster wrong implementation is not a gain. */
template <typename T>
void check_result(benchmark::State& state, T got, T expected) {
  if (got != expected)
    state.SetLabel("WRONG: got " + std::to_string(static_cast<int64_t>(got)) +
                   ", expected " +
                   std::to_string(static_cast<int64_t>(expected)));
}

/* Result of the exclusion chain of the given depth from k_wed_noon: the leaf
 * covers the Sundays, each link inverts it. */
time_t chain_expected(int depth) {
  return depth % 2 ? k_wed_noon : k_sunday;
}

// ── Engine / agent: protobuf configuration ─────────────────────────────────

cfg::Timerange* add_range(cfg::DaysArray* days, int weekday) {
  switch (weekday) {
    case 0:
      return days->add_sunday();
    case 1:
      return days->add_monday();
    case 2:
      return days->add_tuesday();
    case 3:
      return days->add_wednesday();
    case 4:
      return days->add_thursday();
    case 5:
      return days->add_friday();
    default:
      return days->add_saturday();
  }
}

void add_range(cfg::DaysArray* days,
               int weekday,
               uint64_t start,
               uint64_t end) {
  cfg::Timerange* tr = add_range(days, weekday);
  tr->set_range_start(start);
  tr->set_range_end(end);
}

cfg::Timeperiod pb_named(const std::string& name) {
  cfg::Timeperiod tp;
  tp.set_timeperiod_name(name);
  tp.set_alias(name);
  return tp;
}

/* 24x7: every day, all day long. */
cfg::Timeperiod pb_24x7(const std::string& name = "24x7") {
  cfg::Timeperiod tp = pb_named(name);
  for (int d = 0; d < 7; ++d)
    add_range(tp.mutable_timeranges(), d, 0, k_day);
  return tp;
}

/* Work hours: Monday to Friday, 09:00-17:00. */
cfg::Timeperiod pb_workhours(const std::string& name = "workhours") {
  cfg::Timeperiod tp = pb_named(name);
  for (int d = 1; d <= 5; ++d)
    add_range(tp.mutable_timeranges(), d, k_9h, k_17h);
  return tp;
}

/* Exception only: the third Monday of every month, 09:00-17:00. */
cfg::Timeperiod pb_third_monday() {
  cfg::Timeperiod tp = pb_named("third_monday");
  cfg::Daterange* dr = tp.mutable_exceptions()->add_week_day();
  dr->set_type(cfg::Daterange::week_day);
  dr->set_swday(1);
  dr->set_swday_offset(3);
  dr->set_ewday(1);
  dr->set_ewday_offset(3);
  cfg::Timerange* tr = dr->add_timerange();
  tr->set_range_start(k_9h);
  tr->set_range_end(k_17h);
  return tp;
}

/* Wednesdays, all day long: excluded from the work hours. */
cfg::Timeperiod pb_wednesdays() {
  cfg::Timeperiod tp = pb_named("wednesdays");
  add_range(tp.mutable_timeranges(), 3, 0, k_day);
  return tp;
}

/* The configurations of a scenario, by name. */
using pb_map = absl::flat_hash_map<std::string, const cfg::Timeperiod*>;

struct pb_set {
  std::vector<std::unique_ptr<cfg::Timeperiod>> storage;
  pb_map by_name;

  const cfg::Timeperiod* add(cfg::Timeperiod tp) {
    storage.push_back(std::make_unique<cfg::Timeperiod>(std::move(tp)));
    const cfg::Timeperiod* retval = storage.back().get();
    by_name[retval->timeperiod_name()] = retval;
    return retval;
  }
};

/* Work hours excluding Wednesdays. */
const cfg::Timeperiod* pb_add_workhours_excl(pb_set& set) {
  set.add(pb_wednesdays());
  cfg::Timeperiod tp = pb_workhours("work_excl");
  tp.mutable_exclude()->add_data("wednesdays");
  return set.add(std::move(tp));
}

/* 24x7 excluding an exception that lasts five years and ends on Saturday
 * 2035-01-06 (a long maintenance window): every exclusion check walks the
 * exception from its start. */
const cfg::Timeperiod* pb_add_long_exception_excl(pb_set& set) {
  cfg::Timeperiod maintenance = pb_named("maintenance");
  cfg::add_timeperiod_directive(maintenance, "2030-01-01 - 2035-01-06",
                                "00:00-24:00");
  set.add(std::move(maintenance));
  cfg::Timeperiod tp = pb_24x7("long_excl");
  tp.mutable_exclude()->add_data("maintenance");
  return set.add(std::move(tp));
}

/* chain_0 excludes chain_1 ... excludes chain_<depth>. The leaf covers the
 * Sundays and every link is 24x7, so each level stays satisfiable within a
 * week: the cost is the recursion, not a one-year scan. */
const cfg::Timeperiod* pb_add_chain(pb_set& set, int depth) {
  cfg::Timeperiod leaf = pb_named("chain_" + std::to_string(depth));
  add_range(leaf.mutable_timeranges(), 0, 0, k_day);
  set.add(std::move(leaf));
  const cfg::Timeperiod* root = nullptr;
  for (int i = depth - 1; i >= 0; --i) {
    cfg::Timeperiod link = pb_24x7("chain_" + std::to_string(i));
    link.mutable_exclude()->add_data("chain_" + std::to_string(i + 1));
    root = set.add(std::move(link));
  }
  return root;
}

/* The timeperiods of a set built and resolved as the shared library expects
 * them: every period is known by name, exclusions point to the live objects. */
struct lib_periods {
  absl::flat_hash_map<std::string, std::shared_ptr<ctp::timeperiod>> all;
  std::shared_ptr<ctp::timeperiod> root;

  lib_periods(const pb_set& set, const std::string& root_name) {
    for (const auto& pb : set.storage)
      all[pb->timeperiod_name()] = std::make_shared<ctp::timeperiod>(*pb);
    uint32_t warnings = 0, errors = 0;
    for (const auto& pb : set.storage)
      all[pb->timeperiod_name()]->resolve(pb->exclude().data(), all, warnings,
                                          errors);
    root = all[root_name];
  }
};

void engine_check(benchmark::State& state,
                  const cfg::Timeperiod& tp,
                  time_t t,
                  bool expected,
                  const pb_set& set) {
  lib_periods periods(set, tp.timeperiod_name());
  const ctp::timeperiod& p = *periods.root;
  check_result(state, p.check_time_against_period(t), expected);
  for (auto _ : state) {
    bool ok = p.check_time_against_period(t);
    benchmark::DoNotOptimize(ok);
  }
}

void engine_gnvt(benchmark::State& state,
                 const cfg::Timeperiod& tp,
                 time_t t,
                 time_t expected,
                 const pb_set& set) {
  lib_periods periods(set, tp.timeperiod_name());
  const ctp::timeperiod& p = *periods.root;
  check_result(state, p.get_next_valid_time(t), expected);
  for (auto _ : state) {
    time_t valid = p.get_next_valid_time(t);
    benchmark::DoNotOptimize(valid);
  }
}

// ── BAM: text from the database, converted then built ──────────────────────

cfg::Timeperiod bam_named(const std::string& name) {
  return pb_named(name);
}

constexpr const char* weekday_names[] = {"sunday",    "monday",   "tuesday",
                                         "wednesday", "thursday", "friday",
                                         "saturday"};

/* Sets the same text on the given days, as a mod_bam_reporting_timeperiods
 * row does. */
void bam_set_days(cfg::Timeperiod& tp,
                  int first,
                  int last,
                  const std::string& text) {
  for (int d = first; d <= last; ++d)
    cfg::add_timeperiod_directive(tp, weekday_names[d], text);
}

lib_periods bam_24x7() {
  pb_set set;
  cfg::Timeperiod tp = bam_named("24x7");
  bam_set_days(tp, 0, 6, "00:00-24:00");
  set.add(std::move(tp));
  return lib_periods(set, "24x7");
}

cfg::Timeperiod bam_workhours_pb(const std::string& name) {
  cfg::Timeperiod tp = bam_named(name);
  bam_set_days(tp, 1, 5, "09:00-17:00");
  return tp;
}

lib_periods bam_workhours() {
  pb_set set;
  set.add(bam_workhours_pb("workhours"));
  return lib_periods(set, "workhours");
}

lib_periods bam_third_monday() {
  pb_set set;
  cfg::Timeperiod tp = bam_named("third_monday");
  cfg::add_timeperiod_directive(tp, "monday 3", "09:00-17:00");
  set.add(std::move(tp));
  return lib_periods(set, "third_monday");
}

lib_periods bam_workhours_excl() {
  pb_set set;
  cfg::Timeperiod wednesdays = bam_named("wednesdays");
  bam_set_days(wednesdays, 3, 3, "00:00-24:00");
  set.add(std::move(wednesdays));
  cfg::Timeperiod tp = bam_workhours_pb("work_excl");
  tp.mutable_exclude()->add_data("wednesdays");
  set.add(std::move(tp));
  return lib_periods(set, "work_excl");
}

lib_periods bam_chain(int depth) {
  pb_set set;
  cfg::Timeperiod leaf = bam_named("chain_" + std::to_string(depth));
  bam_set_days(leaf, 0, 0, "00:00-24:00");
  set.add(std::move(leaf));
  for (int i = depth - 1; i >= 0; --i) {
    cfg::Timeperiod link = bam_named("chain_" + std::to_string(i));
    bam_set_days(link, 0, 6, "00:00-24:00");
    link.mutable_exclude()->add_data("chain_" + std::to_string(i + 1));
    set.add(std::move(link));
  }
  return lib_periods(set, "chain_0");
}

void bam_is_valid(benchmark::State& state,
                  const lib_periods& periods,
                  time_t t,
                  bool expected) {
  const ctp::timeperiod& tp = *periods.root;
  check_result(state, tp.check_time_against_period(t), expected);
  for (auto _ : state) {
    bool ok = tp.check_time_against_period(t);
    benchmark::DoNotOptimize(ok);
  }
}

/* BAM searches without raising the instant to now, and gets -1 when the
 * period never becomes valid. */
void bam_next_valid(benchmark::State& state,
                    const lib_periods& periods,
                    time_t t,
                    time_t expected) {
  const ctp::timeperiod& tp = *periods.root;
  check_result(state, tp.get_next_valid_time(t, true), expected);
  for (auto _ : state) {
    time_t valid = tp.get_next_valid_time(t, true);
    benchmark::DoNotOptimize(valid);
  }
}

void bam_duration_intersect(benchmark::State& state,
                            const lib_periods& periods,
                            time_t start,
                            time_t end,
                            uint32_t expected) {
  const ctp::timeperiod& tp = *periods.root;
  check_result(state, tp.duration_intersect(start, end), expected);
  for (auto _ : state) {
    uint32_t duration = tp.duration_intersect(start, end);
    benchmark::DoNotOptimize(duration);
  }
}

// ── Engine: check_time_against_period ──────────────────────────────────────

void BM_engine_check_24x7(benchmark::State& state) {
  pb_set set;
  engine_check(state, *set.add(pb_24x7()), k_wed_noon, true, set);
}
BENCHMARK(BM_engine_check_24x7);

void BM_engine_check_workhours_inside(benchmark::State& state) {
  pb_set set;
  engine_check(state, *set.add(pb_workhours()), k_wed_noon, true, set);
}
BENCHMARK(BM_engine_check_workhours_inside);

void BM_engine_check_workhours_outside(benchmark::State& state) {
  pb_set set;
  engine_check(state, *set.add(pb_workhours()), k_sat_evening, false, set);
}
BENCHMARK(BM_engine_check_workhours_outside);

void BM_engine_check_exceptions(benchmark::State& state) {
  pb_set set;
  engine_check(state, *set.add(pb_third_monday()), k_wed_noon, false, set);
}
BENCHMARK(BM_engine_check_exceptions);

void BM_engine_check_exclusion(benchmark::State& state) {
  pb_set set;
  engine_check(state, *pb_add_workhours_excl(set), k_wed_noon, false, set);
}
BENCHMARK(BM_engine_check_exclusion);

// ── Engine: get_next_valid_time ────────────────────────────────────────────

void BM_engine_gnvt_24x7(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_24x7()), k_sat_evening, k_sat_evening, set);
}
BENCHMARK(BM_engine_gnvt_24x7);

/* Cheap: the instant is already valid. */
void BM_engine_gnvt_workhours_immediate(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_workhours()), k_wed_noon, k_wed_noon, set);
}
BENCHMARK(BM_engine_gnvt_workhours_immediate);

/* Saturday evening: the search goes on to Monday morning. */
void BM_engine_gnvt_workhours_search(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_workhours()), k_sat_evening, k_mon_morning,
              set);
}
BENCHMARK(BM_engine_gnvt_workhours_search);

/* Same search across the switch to summer time. */
void BM_engine_gnvt_workhours_dst(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_workhours()), k_sat_before_dst,
              k_mon_after_dst, set);
}
BENCHMARK(BM_engine_gnvt_workhours_dst);

void BM_engine_gnvt_exceptions(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_third_monday()), k_wed_noon, k_third_monday,
              set);
}
BENCHMARK(BM_engine_gnvt_exceptions);

/* From a Wednesday, the excluded day: the next valid time is Thursday. */
void BM_engine_gnvt_exclusion(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *pb_add_workhours_excl(set), k_wed_noon, k_thu_morning,
              set);
}
BENCHMARK(BM_engine_gnvt_exclusion);

void BM_engine_gnvt_exclusion_chain(benchmark::State& state) {
  pb_set set;
  const int depth = static_cast<int>(state.range(0));
  const cfg::Timeperiod* root = pb_add_chain(set, depth);
  engine_gnvt(state, *root, k_wed_noon, chain_expected(depth), set);
}
BENCHMARK(BM_engine_gnvt_exclusion_chain)->RangeMultiplier(2)->Range(1, 16);

/* A period without any range, as Centreon's "none": never valid, Engine falls
 * back to the instant itself. */
void BM_engine_gnvt_none(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *set.add(pb_named("none")), k_wed_noon, k_wed_noon, set);
}
BENCHMARK(BM_engine_gnvt_none);

/* From Wednesday, inside the excluded exception: valid again on Sunday. */
void BM_engine_gnvt_long_exception_excl(benchmark::State& state) {
  pb_set set;
  engine_gnvt(state, *pb_add_long_exception_excl(set), k_wed_noon, k_sunday,
              set);
}
BENCHMARK(BM_engine_gnvt_long_exception_excl);

/* Loading the timezone of a host, a service or a contact from its directive.
 * Engine did it before each computation; it now does it once, when the
 * directive is set, so this is the cost saved per computation. */
void engine_timezone_resolve(benchmark::State& state, const std::string& name) {
  for (auto _ : state) {
    absl::TimeZone tz =
        ctp::string_to_timezone(name).value_or(ctp::local_timezone());
    benchmark::DoNotOptimize(tz);
  }
}

void BM_engine_timezone_resolve_named(benchmark::State& state) {
  engine_timezone_resolve(state, ":Europe/Paris");
}
BENCHMARK(BM_engine_timezone_resolve_named);

/* No timezone directive, the most common case: the local timezone. */
void BM_engine_timezone_resolve_empty(benchmark::State& state) {
  engine_timezone_resolve(state, "");
}
BENCHMARK(BM_engine_timezone_resolve_empty);

// ── Agent: lookup by name, then computation ────────────────────────────────

/* The agent keeps its timeperiods by name and checks a service's period
 * before each check, then looks for the next valid time when it is out. */
struct agent_periods {
  std::vector<std::unique_ptr<cfg::Timeperiod>> storage;
  absl::flat_hash_map<std::string, const cfg::Timeperiod*> by_name;

  agent_periods() {
    for (int i = 0; i < k_agent_periods; ++i) {
      storage.push_back(std::make_unique<cfg::Timeperiod>(
          pb_workhours("workhours_" + std::to_string(i))));
      by_name[storage.back()->timeperiod_name()] = storage.back().get();
    }
  }
};

void BM_agent_in_period_inside(benchmark::State& state) {
  agent_periods periods;
  const std::string name = "workhours_" + std::to_string(k_agent_periods / 2);
  check_result(state,
               com::centreon::common::is_time_in_period_by_name(
                   k_wed_noon, name, periods.by_name),
               true);
  for (auto _ : state) {
    bool ok = com::centreon::common::is_time_in_period_by_name(k_wed_noon, name,
                                                               periods.by_name);
    benchmark::DoNotOptimize(ok);
  }
}
BENCHMARK(BM_agent_in_period_inside);

void BM_agent_next_valid_outside(benchmark::State& state) {
  agent_periods periods;
  const std::string name = "workhours_" + std::to_string(k_agent_periods / 2);
  check_result(state,
               com::centreon::common::next_valid_time_in_period_by_name(
                   k_sat_evening, name, periods.by_name),
               k_mon_morning);
  for (auto _ : state) {
    time_t valid = com::centreon::common::next_valid_time_in_period_by_name(
        k_sat_evening, name, periods.by_name);
    benchmark::DoNotOptimize(valid);
  }
}
BENCHMARK(BM_agent_next_valid_outside);

// ── BAM ────────────────────────────────────────────────────────────────────

void BM_bam_is_valid_24x7(benchmark::State& state) {
  bam_is_valid(state, bam_24x7(), k_wed_noon, true);
}
BENCHMARK(BM_bam_is_valid_24x7);

void BM_bam_is_valid_workhours_inside(benchmark::State& state) {
  bam_is_valid(state, bam_workhours(), k_wed_noon, true);
}
BENCHMARK(BM_bam_is_valid_workhours_inside);

void BM_bam_is_valid_workhours_outside(benchmark::State& state) {
  bam_is_valid(state, bam_workhours(), k_sat_evening, false);
}
BENCHMARK(BM_bam_is_valid_workhours_outside);

void BM_bam_next_valid_workhours_search(benchmark::State& state) {
  bam_next_valid(state, bam_workhours(), k_sat_evening, k_mon_morning);
}
BENCHMARK(BM_bam_next_valid_workhours_search);

void BM_bam_next_valid_workhours_dst(benchmark::State& state) {
  bam_next_valid(state, bam_workhours(), k_sat_before_dst, k_mon_after_dst);
}
BENCHMARK(BM_bam_next_valid_workhours_dst);

void BM_bam_next_valid_exceptions(benchmark::State& state) {
  bam_next_valid(state, bam_third_monday(), k_wed_noon, k_third_monday);
}
BENCHMARK(BM_bam_next_valid_exceptions);

void BM_bam_next_valid_exclusion(benchmark::State& state) {
  bam_next_valid(state, bam_workhours_excl(), k_wed_noon, k_thu_morning);
}
BENCHMARK(BM_bam_next_valid_exclusion);

void BM_bam_next_valid_exclusion_chain(benchmark::State& state) {
  const int depth = static_cast<int>(state.range(0));
  bam_next_valid(state, bam_chain(depth), k_wed_noon, chain_expected(depth));
}
BENCHMARK(BM_bam_next_valid_exclusion_chain)->RangeMultiplier(2)->Range(1, 16);

/* Availability over one month, as the BAM reporting computes it. */
void BM_bam_duration_intersect_month_24x7(benchmark::State& state) {
  bam_duration_intersect(state, bam_24x7(), k_jan_start, k_feb_start,
                         k_jan_24x7);
}
BENCHMARK(BM_bam_duration_intersect_month_24x7);

void BM_bam_duration_intersect_month_workhours(benchmark::State& state) {
  bam_duration_intersect(state, bam_workhours(), k_jan_start, k_feb_start,
                         k_jan_workhours);
}
BENCHMARK(BM_bam_duration_intersect_month_workhours);

void BM_bam_duration_intersect_month_exclusion(benchmark::State& state) {
  bam_duration_intersect(state, bam_workhours_excl(), k_jan_start, k_feb_start,
                         k_jan_workhours_excl);
}
BENCHMARK(BM_bam_duration_intersect_month_exclusion);

}  // namespace

int main(int argc, char** argv) {
  /* The timezone of the machine must not change the figures: every
   * implementation works in Europe/Paris, which has a summer time. */
  setenv("TZ", ":Europe/Paris", 1);
  tzset();

  /* The timeperiods log through log_v2. */
  com::centreon::common::log_v2::log_v2::load("timeperiods_bench");

  benchmark::Initialize(&argc, argv);
  if (benchmark::ReportUnrecognizedArguments(argc, argv))
    return 1;
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
  com::centreon::common::log_v2::log_v2::unload();
  return 0;
}
