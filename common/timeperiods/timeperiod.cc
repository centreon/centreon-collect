/**
 * Copyright 2011-2013 Merethis
 * Copyright 2014-2026 Centreon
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
 *
 */

#include <fmt/ranges.h>
#include <spdlog/logger.h>
#include <spdlog/spdlog.h>

#include "absl/container/flat_hash_set.h"
#include "absl/time/civil_time.h"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/timeperiods/timeperiod.hh"
#include "common/timeperiods/timeperiod_detail.hh"

using namespace com::centreon;
using com::centreon::exceptions::msg_fmt;

namespace com::centreon::common::timeperiods {

namespace {

/**
 *  Stateless replacement for localtime_r: break a time_t down into local civil
 *  fields expressed in @p tz, without touching any process-global TZ state.
 *
 *  @param[in]  when  Instant to convert.
 *  @param[in]  tz    Timezone the civil fields are expressed in.
 *  @param[out] out   Filled broken-down time.
 */
inline void tm_from_time(time_t when,
                         const absl::TimeZone& tz,
                         struct tm* out) {
  *out = absl::ToTM(absl::FromTimeT(when), tz);
}

/**
 *  Midnight (00:00:00) of a civil day, expressed in @p tz, as a time_t. A
 *  nonexistent midnight (timezones whose DST transition falls on 00:00) is
 *  resolved to the pre-transition instant, matching mktime with
 *  tm_isdst = -1.
 */
inline time_t civil_midnight(absl::CivilDay d, const absl::TimeZone& tz) {
  return absl::ToTimeT(
      tz.At(absl::CivilSecond(d.year(), d.month(), d.day(), 0, 0, 0)).pre);
}

// Maps a tm_wday (0 = Sunday) to the corresponding absl::Weekday.
constexpr absl::Weekday k_weekday[7] = {
    absl::Weekday::sunday,    absl::Weekday::monday,   absl::Weekday::tuesday,
    absl::Weekday::wednesday, absl::Weekday::thursday, absl::Weekday::friday,
    absl::Weekday::saturday};

}  // namespace

/**
 * @brief Constructor of a timeperiod from its configuration protobuf object.
 *
 * @param obj The configuration protobuf object.
 *
 * @throw msg_fmt if the name or the alias is empty.
 */
timeperiod::timeperiod(
    const com::centreon::engine::configuration::Timeperiod& obj)
    : _name{obj.timeperiod_name()}, _alias{obj.alias()} {
  if (_name.empty() || _alias.empty())
    throw msg_fmt("Could not register time period '{}': empty name or alias",
                  _name);

  // Fill time period structure.
  for (auto& r : obj.timeranges().sunday())
    days[0].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().monday())
    days[1].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().tuesday())
    days[2].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().wednesday())
    days[3].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().thursday())
    days[4].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().friday())
    days[5].emplace_back(r.range_start(), r.range_end());
  for (auto& r : obj.timeranges().saturday())
    days[6].emplace_back(r.range_start(), r.range_end());

  auto fill_exceptions = [this](const auto& obj_daterange, int idx) {
    for (auto& r : obj_daterange) {
      timerange_list trs;
      for (const auto& t : r.timerange())
        trs.emplace_back(t.range_start(), t.range_end());
      exceptions[idx].emplace_back(
          static_cast<daterange::type_range>(r.type()), r.syear(), r.smon(),
          r.smday(), r.swday(), r.swday_offset(), r.eyear(), r.emon(),
          r.emday(), r.ewday(), r.ewday_offset(), r.skip_interval(), trs);
    }
  };

  fill_exceptions(obj.exceptions().calendar_date(), 0);
  fill_exceptions(obj.exceptions().month_date(), 1);
  fill_exceptions(obj.exceptions().month_day(), 2);
  fill_exceptions(obj.exceptions().month_week_day(), 3);
  fill_exceptions(obj.exceptions().week_day(), 4);
}

/**
 * @brief Replace the exceptions (date ranges) by those of the configuration,
 * each kept in the list of its type.
 *
 * @param array Exceptions of the configuration, by type.
 */
void timeperiod::set_exceptions(
    const com::centreon::engine::configuration::ExceptionArray& array) {
  for (auto& e : exceptions)
    e.clear();

  auto fill_exceptions = [this](const auto& obj_daterange, int idx) {
    for (auto& r : obj_daterange) {
      timerange_list trs;
      for (const auto& t : r.timerange())
        trs.emplace_back(t.range_start(), t.range_end());
      exceptions[idx].emplace_back(
          static_cast<daterange::type_range>(r.type()), r.syear(), r.smon(),
          r.smday(), r.swday(), r.swday_offset(), r.eyear(), r.emon(),
          r.emday(), r.ewday(), r.ewday_offset(), r.skip_interval(), trs);
    }
  };

  fill_exceptions(array.calendar_date(), 0);
  fill_exceptions(array.month_date(), 1);
  fill_exceptions(array.month_day(), 2);
  fill_exceptions(array.month_week_day(), 3);
  fill_exceptions(array.week_day(), 4);
}

/**
 * @brief Set the name of the timeperiod.
 *
 * @param name The new name.
 */
void timeperiod::set_name(std::string const& name) {
  _name = name;
}

/**
 * @brief Set the alias of the timeperiod.
 *
 * @param alias The new alias.
 */
void timeperiod::set_alias(std::string const& alias) {
  _alias = alias;
}

/**
 *  Equal operator.
 *
 *  @param[in] obj The object to compare with.
 *
 *  @return True if both timeperiods have the same name, alias, exclusions,
 *  exceptions and weekly ranges, otherwise false.
 */
bool timeperiod::operator==(timeperiod const& obj) noexcept {
  if (_name == obj._name && _alias == obj._alias &&
      _exclusions == obj._exclusions) {
    for (uint32_t i{0}; i < exceptions.size(); ++i)
      if (exceptions[i] != obj.exceptions[i])
        return false;
    for (uint32_t i{0}; i < days.size(); ++i)
      if (days[i] != obj.days[i])
        return false;
    return true;
  }
  return false;
}

/**
 *  Not equal operator.
 *
 *  @param[in] obj The object to compare with.
 *
 *  @return True if is not the same object, otherwise false.
 */
bool timeperiod::operator!=(timeperiod const& obj) noexcept {
  return !(*this == obj);
}

/**
 *  Add a round number of civil days to a midnight, DST-safe.
 *
 *  @param[in] midnight  Midnight of base day.
 *  @param[in] days      Number of days to add.
 *  @param[in] tz        Timezone the dates are expressed in.
 *
 *  @return Midnight of the day @p days later.
 */
time_t add_round_days_to_midnight(time_t midnight,
                                  int days,
                                  const absl::TimeZone& tz) {
  // `midnight` is a real midnight; return the midnight `days` civil days later.
  // Civil-day arithmetic is DST-immune, so the old "+12h then snap to midnight"
  // trick is no longer needed.
  absl::CivilDay base = absl::ToCivilDay(absl::FromTimeT(midnight), tz);
  return civil_midnight(base + days, tz);
}

/**
 *  Returns a time (midnight) of particular (3rd, last) day in a given
 *  month.
 *
 *  @param[in] year      Year.
 *  @param[in] month     Month.
 *  @param[in] monthday  Day in month.
 *
 *  @return Requested timestamp, (time_t)-1 if conversion failed.
 */
time_t calculate_time_from_day_of_month(int year,
                                        int month,
                                        int monthday,
                                        const absl::TimeZone& tz) {
  const int y = year + 1900;
  const int m = month + 1;  // absl::CivilDay months are 1-based.

  // Positive day: that day, unless it overflows into the next month.
  if (monthday > 0) {
    absl::CivilDay d(y, m, monthday);
    if (d.month() != m)
      return (time_t)-1;
    return civil_midnight(d, tz);
  }

  // Negative day: count from the end. Last day = first of next month minus one
  // (CivilDay normalises month 13 to January of the next year). A magnitude
  // reaching or exceeding the month length collapses to the 1st.
  const int last_day = (absl::CivilDay(y, m + 1, 1) - 1).day();
  const int mday = (-monthday >= last_day) ? 1 : (last_day + monthday + 1);
  return civil_midnight(absl::CivilDay(y, m, mday), tz);
}

/**
 *  Returns a time (midnight) of particular (3rd, last) weekday in a
 *  given month.
 *
 *  @param[in] year            Year.
 *  @param[in] month           Month.
 *  @param[in] weekday         Target weekday.
 *  @param[in] weekday_offset  Weekday offset (1 is first, 2 is second,
 *                             -1 is last).
 *
 *  @return Requested timestamp, (time_t)-1 if conversion failed.
 */
time_t calculate_time_from_weekday_of_month(int year,
                                            int month,
                                            int weekday,
                                            int weekday_offset,
                                            const absl::TimeZone& tz) {
  const int y = year + 1900;
  const int m = month + 1;
  if (weekday < 0 || weekday > 6)
    return (time_t)-1;

  const absl::Weekday wd = k_weekday[weekday];

  // Positive offset (3rd thursday): first occurrence on/after the 1st, then
  // advance whole weeks. No more than 5 weekly occurrences are possible.
  if (weekday_offset > 0) {
    absl::CivilDay first(y, m, 1);
    absl::CivilDay occ =
        (absl::GetWeekday(first) == wd) ? first : absl::NextWeekday(first, wd);
    const int weeks = (weekday_offset > 5) ? 5 : weekday_offset;
    occ = occ + (weeks - 1) * 7;
    // If we rolled past the month, the occurrence does not exist.
    if (occ.month() != m)
      return (time_t)-1;
    return civil_midnight(occ, tz);
  }

  // Negative offset (last thursday, 3rd to last tuesday): last occurrence
  // on/before the last day, then step back. The arithmetic (including the %7
  // clamp for magnitudes beyond the number of occurrences) matches the former
  // struct tm implementation.
  absl::CivilDay last = absl::CivilDay(y, m + 1, 1) - 1;
  absl::CivilDay last_occ =
      (absl::GetWeekday(last) == wd) ? last : absl::PrevWeekday(last, wd);
  const int last_occ_day = last_occ.day();
  const int days = (weekday_offset + 1) * 7;  // <= 0
  const int mday =
      (-days >= last_occ_day) ? (last_occ_day % 7) : (last_occ_day + days);
  return civil_midnight(absl::CivilDay(y, m, mday), tz);
}

/**
 *  Internal struct time information.
 */
struct time_info {
  time_t preferred_time;
  tm preftime;
  time_t midnight;
};

namespace {

/**
 *  Fill the day of ti.preferred_time in ti from one civil conversion: the date
 *  fields of preftime (year, month, day, week day, year day; time fields at 0)
 *  and the instant of its midnight.
 *
 *  @param[in,out] ti  Time information whose preferred_time is set.
 *  @param[in]     tz  Timezone the day is expressed in.
 */
void set_day(time_info& ti, const absl::TimeZone& tz) {
  const absl::CivilDay day =
      absl::ToCivilDay(absl::FromTimeT(ti.preferred_time), tz);
  ti.preftime = tm{};
  ti.preftime.tm_year = static_cast<int>(day.year() - 1900);
  ti.preftime.tm_mon = day.month() - 1;
  ti.preftime.tm_mday = day.day();
  // absl::Weekday counts from monday, tm_wday from sunday.
  ti.preftime.tm_wday = (static_cast<int>(absl::GetWeekday(day)) + 1) % 7;
  ti.preftime.tm_yday = absl::GetYearDay(day) - 1;
  ti.preftime.tm_isdst = -1;
  ti.midnight = civil_midnight(day, tz);
}

/**
 *  Calculate start time and end time for date range calendar date.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_calendar_date_to_time_t(daterange const& r,
                                       time_info const& ti,
                                       time_t& start,
                                       time_t& end,
                                       const absl::TimeZone& tz) {
  (void)ti;

  // smon/emon are tm_mon (0-based); CivilDay months are 1-based.
  start = civil_midnight(
      absl::CivilDay(r.get_syear(), r.get_smon() + 1, r.get_smday()), tz);

  // As in Nagios, a single day with a skip interval ("2009-08-11 / 2") has no
  // end: it repeats every skip_interval days from its start.
  bool single_day = r.get_syear() == r.get_eyear() &&
                    r.get_smon() == r.get_emon() &&
                    r.get_smday() == r.get_emday();
  if (r.get_eyear() && !(single_day && r.get_skip_interval() > 1)) {
    // The range is inclusive of its last day, so the exclusive end is the
    // midnight of the day after.
    absl::CivilDay end_day(r.get_eyear(), r.get_emon() + 1, r.get_emday());
    end = civil_midnight(end_day + 1, tz);
  } else
    end = (time_t)-1;

  return true;
}

/**
 *  Calculate start time and end time for date range month date.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_month_date_to_time_t(daterange const& r,
                                    time_info const& ti,
                                    time_t& start,
                                    time_t& end,
                                    const absl::TimeZone& tz) {
  // End before start ?
  bool end_before_start =
      r.get_smon() > r.get_emon() ||
      (r.get_smon() == r.get_emon() && r.get_smday() > r.get_emday());
  // At what year should we start ?
  int year = end_before_start ? ti.preftime.tm_year - 1 : ti.preftime.tm_year;
  bool found = false;
  for (int i = 0; i < 3 && !found; ++i, ++year) {
    start =
        calculate_time_from_day_of_month(year, r.get_smon(), r.get_smday(), tz);
    end = calculate_time_from_day_of_month(year + (end_before_start ? 1 : 0),
                                           r.get_emon(), r.get_emday(), tz);
    // A day that does not exist this year (february 29) is no occurrence:
    // try the next year.
    if (start == (time_t)-1 || end == (time_t)-1)
      continue;
    end = add_round_days_to_midnight(end, 1, tz);
    if (ti.preferred_time < end)
      found = true;
  }

  return found && start < end;
}

/**
 *  Calculate start time and end time for date range month day.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_month_day_to_time_t(daterange const& r,
                                   time_info const& ti,
                                   time_t& start,
                                   time_t& end,
                                   const absl::TimeZone& tz) {
  // Check if there is a month decay between start and end. A negative day
  // counts from the end of the month: compare both days in the current month,
  // so that "day -1 - 2" goes from the last day of a month to the 2nd of the
  // next one and "day -1" stays the last day.
  bool decay;
  if (r.get_smday() >= 0) {
    if (r.get_emday() >= 0)
      decay = (r.get_emday() < r.get_smday());
    else
      decay = false;
  } else {
    const int y = ti.preftime.tm_year + 1900;
    const int m = ti.preftime.tm_mon + 1;
    const int last_day = (absl::CivilDay(y, m + 1, 1) - 1).day();
    auto day_in_month = [last_day](int monthday) {
      if (monthday >= 0)
        return monthday;
      return (-monthday >= last_day) ? 1 : last_day + monthday + 1;
    };
    decay = day_in_month(r.get_smday()) > day_in_month(r.get_emday());
  }

  // To get an interval covering the preferred time, we need two check
  // three different cases. First if there is no month decay, the we
  // check the current month only. If there is a month decay then we
  // need to check last month -> current month and current month -> next
  // month intervals.

  // No decay, current month only.
  if (!decay) {
    start = calculate_time_from_day_of_month(
        ti.preftime.tm_year, ti.preftime.tm_mon, r.get_smday(), tz);
    end = calculate_time_from_day_of_month(
        ti.preftime.tm_year, ti.preftime.tm_mon, r.get_emday(), tz);
    if ((start == (time_t)-1) || (end == (time_t)-1))
      return false;
    end = add_round_days_to_midnight(end, 1, tz);
  }
  // Decay.
  else {
    // Check previous month -> current month.
    int year = ti.preftime.tm_year;
    int month = ti.preftime.tm_mon;
    if (month == 0) {
      --year;
      month = 11;
    } else
      --month;
    start = calculate_time_from_day_of_month(year, month, r.get_smday(), tz);
    end = calculate_time_from_day_of_month(
        ti.preftime.tm_year, ti.preftime.tm_mon, r.get_emday(), tz);
    if ((start == (time_t)-1) || (end == (time_t)-1))
      return false;
    end = add_round_days_to_midnight(end, 1, tz);

    // If interval is invalid, we need to check
    // current month -> next month.
    if (ti.preferred_time >= end) {
      year = ti.preftime.tm_year;
      month = ti.preftime.tm_mon;
      if (month == 11) {
        ++year;
        month = 0;
      } else
        ++month;
      start = calculate_time_from_day_of_month(
          ti.preftime.tm_year, ti.preftime.tm_mon, r.get_smday(), tz);
      end = calculate_time_from_day_of_month(year, month, r.get_emday(), tz);
      if ((start == (time_t)-1) || (end == (time_t)-1))
        return false;
      end = add_round_days_to_midnight(end, 1, tz);
    }
  }

  return start < end;
}

/**
 *  Calculate start time and end time for date range month week day.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_month_week_day_to_time_t(daterange const& r,
                                        time_info const& ti,
                                        time_t& start,
                                        time_t& end,
                                        const absl::TimeZone& tz) {
  // Check if there is a year decay between start and end.
  bool decay = r.get_smon() > r.get_emon();

  // No decay, check current year only.
  if (!decay) {
    start = calculate_time_from_weekday_of_month(ti.preftime.tm_year,
                                                 r.get_smon(), r.get_swday(),
                                                 r.get_swday_offset(), tz);
    end = calculate_time_from_weekday_of_month(ti.preftime.tm_year,
                                               r.get_emon(), r.get_ewday(),
                                               r.get_ewday_offset(), tz);
    if ((start == (time_t)-1) || (end == (time_t)-1))
      return false;
    end = add_round_days_to_midnight(end, 1, tz);
  }
  // Decay, check previous year -> current year and
  // current year -> next year intervals.
  else {
    // Check previous year -> current year.
    start = calculate_time_from_weekday_of_month(ti.preftime.tm_year - 1,
                                                 r.get_smon(), r.get_swday(),
                                                 r.get_swday_offset(), tz);
    end = calculate_time_from_weekday_of_month(ti.preftime.tm_year,
                                               r.get_emon(), r.get_ewday(),
                                               r.get_ewday_offset(), tz);
    if ((start == (time_t)-1) || (end == (time_t)-1))
      return false;
    end = add_round_days_to_midnight(end, 1, tz);

    // If interval is invalid, we need to check
    // current year -> next year.
    if (ti.preferred_time >= end) {
      start = calculate_time_from_weekday_of_month(ti.preftime.tm_year,
                                                   r.get_smon(), r.get_swday(),
                                                   r.get_swday_offset(), tz);
      end = calculate_time_from_weekday_of_month(ti.preftime.tm_year + 1,
                                                 r.get_emon(), r.get_ewday(),
                                                 r.get_ewday_offset(), tz);
      if ((start == (time_t)-1) || (end == (time_t)-1))
        return false;
      end = add_round_days_to_midnight(end, 1, tz);
    }
  }

  return start < end;
}

/**
 *  Calculate start time and end time for date range week day.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_week_day_to_time_t(daterange const& r,
                                  time_info const& ti,
                                  time_t& start,
                                  time_t& end,
                                  const absl::TimeZone& tz) {
  // What year/month should we use ?
  int year;
  int month;
  year = ti.preftime.tm_year;
  month = ti.preftime.tm_mon;

  while (true) {
    // Calculate time of specified weekday of month.
    start = calculate_time_from_weekday_of_month(year, month, r.get_swday(),
                                                 r.get_swday_offset(), tz);

    // Use same year and month as was calculated for start time above.
    end = calculate_time_from_weekday_of_month(year, month, r.get_ewday(),
                                               r.get_ewday_offset(), tz);
    if (end == (time_t)-1) {
      // End date can't be helped, so skip it.
      if (r.get_ewday_offset() < 0)
        return false;

      // Else end date slipped past end of month, so use last day
      // of month as end date.
      int end_month;
      int end_year;
      if (month != 11) {
        end_month = month + 1;
        end_year = year;
      } else {
        end_month = 0;
        end_year = year + 1;
      }
      end = calculate_time_from_day_of_month(end_year, end_month, 0, tz);
    } else
      end = add_round_days_to_midnight(end, 1, tz);

    // Error checking.
    if (((time_t)-1 == start) || ((time_t)-1 == end) || (start > end))
      return false;

    // We should have an interval that includes or is above
    // preferred time.
    if (ti.preferred_time < end)
      break;
    // Advance to next month (or year) if we've passed this weekday of
    // this month already.
    else {
      month = ti.preftime.tm_mon;
      if (month != 11)
        ++month;
      else {
        month = 0;
        ++year;
      }
    }
  }

  return true;
}

/**
 *  Calculate start time and end time for date range.
 *
 *  @param[in]  r      Range to calculate start time and end time.
 *  @param[in]  type   Date range type.
 *  @param[in]  ti     Time informations.
 *  @param[out] start  Variable to fill start time.
 *  @param[out] end    Variable to fill end time.
 *
 *  @return True on success, otherwise false.
 */
bool daterange_to_time_t(daterange const& r,
                         uint32_t type,
                         time_info const* ti,
                         time_t& start,
                         time_t& end,
                         const absl::TimeZone& tz) {
  typedef bool (*pfunc)(daterange const&, time_info const&, time_t&, time_t&,
                        const absl::TimeZone&);
  static pfunc tabfunc[] = {
      &daterange_calendar_date_to_time_t,   // 2009-08-11
      &daterange_month_date_to_time_t,      // january 1
      &daterange_month_day_to_time_t,       // day 3
      &daterange_month_week_day_to_time_t,  // thursday 2 april
      &daterange_week_day_to_time_t         // wednesday 1
  };

  if (type >= sizeof(tabfunc) / sizeof(*tabfunc))
    return false;
  if (!(*tabfunc[type])(r, *ti, start, end, tz))
    return false;

  // If skipping days...
  if (r.get_skip_interval() > 1) {
    // Advance to the next possible skip date
    if (start < ti->preferred_time) {
      // How many days have passed between skip start date and preferred
      // time? Counted in civil days: a DST change between them makes the
      // difference in seconds one hour short of a whole number of days.
      const int64_t days = absl::ToCivilDay(absl::FromTimeT(ti->midnight), tz) -
                           absl::ToCivilDay(absl::FromTimeT(start), tz);

      // Advance start date to next skip day
      if (!(days % r.get_skip_interval()))
        start = add_round_days_to_midnight(start, days, tz);
      else
        start = add_round_days_to_midnight(
            start,
            days - (days % r.get_skip_interval()) + r.get_skip_interval(), tz);
    }
  }

  return true;
}

/**
 *  Get the earliest midnight of day that includes preferred time or
 *  occurs later.
 *
 *  @param[in] preferred_time     Preferred time.
 *  @param[in] drange             Date range.
 *  @param[in] drange_start_time  Date range start time.
 *  @param[in] drange_end_time    Date range end time.
 *  @param[in] tz                 Timezone the dates are expressed in.
 *
 *  @return Earliest midnight, or -1 when the range ends before it.
 */
time_t earliest_midnight_in_daterange(time_t preferred_time,
                                      const daterange& drange,
                                      time_t drange_start_time,
                                      time_t drange_end_time,
                                      const absl::TimeZone& tz) {
  if (drange_end_time != (time_t)-1 && drange_start_time >= drange_end_time)
    return (time_t)-1;
  if (preferred_time < drange_start_time)
    return drange_start_time;

  // The occurrences are the start day, then every skip interval: the first
  // one on or after the day of preferred_time, computed directly instead of
  // walking the range from its start.
  const absl::CivilDay first =
      absl::ToCivilDay(absl::FromTimeT(drange_start_time), tz);
  const int64_t days =
      absl::ToCivilDay(absl::FromTimeT(preferred_time), tz) - first;
  const int64_t skip = std::max(1, drange.get_skip_interval());
  const int64_t offset = (days + skip - 1) / skip * skip;
  const time_t candidate =
      offset == 0 ? drange_start_time : civil_midnight(first + offset, tz);
  if (drange_end_time != (time_t)-1 && candidate >= drange_end_time)
    return (time_t)-1;
  return candidate;
}

/**
 *  Get time range limits.
 *
 *  @param[in]  trange       Time range.
 *  @param[in]  midnight     Midnight of day.
 *  @param[out] range_start  Start of time range in this specific day.
 *  @param[out] range_end    End of time range in this specific day.
 *
 *  @return True when the range is not empty on that day. An empty range
 *  (00:00-00:00, or a range that a DST gap squeezes to one instant) holds no
 *  valid time: as an exception, it makes the whole day invalid.
 */
bool timerange_to_time_t(const timerange& trange,
                         struct tm const* midnight,
                         time_t& range_start,
                         time_t& range_end,
                         const absl::TimeZone& tz) {
  // The instant at a seconds-since-midnight offset on `midnight`'s day, built
  // directly in civil time. Like the former mktime path, only the hour and
  // minute of the offset are used (the seconds come from `midnight`), and an
  // offset of 24:00 normalises to the next day's midnight.
  auto at = [&](int offset) {
    return absl::ToTimeT(
        tz.At(absl::CivilSecond(midnight->tm_year + 1900, midnight->tm_mon + 1,
                                midnight->tm_mday, offset / 3600,
                                (offset / 60) % 60, midnight->tm_sec))
            .pre);
  };
  range_start = at(trange.get_range_start());
  range_end = at(trange.get_range_end());
  return range_start < range_end;
}

}  // namespace

/**
 *  See if the specified time falls into a valid time range in this time period.
 *
 *  @param[in] test_time  Time to test.
 *  @param[in] tz         Timezone the period is evaluated in.
 *  @param[in] logger     Logger tracing the search, nullptr for none.
 *
 *  @return true if test_time is within the period.
 */
bool timeperiod::check_time_against_period(time_t test_time,
                                           const absl::TimeZone& tz,
                                           spdlog::logger* logger) const {
  // Faked next valid time must be tested time.
  time_t next_valid_time = get_next_valid_time(test_time, false, tz, logger);
  if (logger)
    SPDLOG_LOGGER_TRACE(logger, "check_time_against_period {} ret={}", _name,
                        next_valid_time == test_time);

  return next_valid_time == test_time;
}

/**
 *  See if the specified time falls into a valid time range in this time period,
 *  for the notification logic (a period with no valid time is restrictive here,
 *  unlike the regular check above).
 *
 *  @param[in] test_time  Time to test.
 *  @param[in] tz         Timezone the period is evaluated in.
 *  @param[in] logger     Logger tracing the search, nullptr for none.
 *
 *  @return true if test_time is within the period.
 */
bool timeperiod::check_time_against_period_for_notif(
    time_t test_time,
    const absl::TimeZone& tz,
    spdlog::logger* logger) const {
  // Faked next valid time must be tested time.
  time_t next_valid_time = get_next_valid_time(test_time, true, tz, logger);
  if (logger)
    SPDLOG_LOGGER_TRACE(logger, "check_time_against_period_for_notif {} ret={}",
                        _name, next_valid_time == test_time);
  return next_valid_time == test_time;
}

/**
 *  Get the next invalid time within this time period (used to compute
 *  exclusions): the instant at which the period stops being valid.
 *
 *  Returns the end of the timerange that contains preferred_time, the start of
 *  an exclusion that cuts the current window short, or preferred_time itself
 *  when it is already outside the period. Only the day containing
 *  preferred_time is examined: a fixed instant cannot fall inside a future
 *  day's range.
 *
 *  @param[in]     preferred_time   The preferred time to check.
 *  @param[in]     notif_timeperiod If called for the notification logic.
 *  @param[in]     tz               Timezone the period is evaluated in.
 *  @param[in]     logger           Logger tracing the search, nullptr for
 *                                  none; passed down to the exclusions.
 *
 *  @return The next invalid time.
 */
time_t timeperiod::get_next_invalid_time(time_t preferred_time,
                                         bool notif_timeperiod,
                                         const absl::TimeZone& tz,
                                         spdlog::logger* logger) const {
  // Compute time information for preferred_time.
  time_info ti;
  ti.preferred_time = preferred_time;
  set_day(ti, tz);

  time_t earliest_time = (time_t)-1;

  // Browse date range exceptions: the end of the timerange covering
  // preferred_time is when the period stops being valid. As in
  // get_next_valid_time(), the first type with an exception covering the day
  // replaces the lower types and the weekly schedule for that day.
  bool day_overridden = false;
  for (uint32_t daterange_type = 0;
       daterange_type < DATERANGE_TYPES && earliest_time == (time_t)-1 &&
       !day_overridden;
       ++daterange_type) {
    for (auto& dr : exceptions[daterange_type]) {
      time_t daterange_start_time = (time_t)-1;
      time_t daterange_end_time = (time_t)-1;
      if (!daterange_to_time_t(dr, daterange_type, &ti, daterange_start_time,
                               daterange_end_time, tz) ||
          (daterange_end_time != (time_t)-1 &&
           preferred_time >= daterange_end_time))
        continue;
      // Only an exception active on the day of preferred_time matters.
      if (earliest_midnight_in_daterange(preferred_time, dr,
                                         daterange_start_time,
                                         daterange_end_time, tz) != ti.midnight)
        continue;
      day_overridden = true;
      for (const auto& tr : dr.get_timerange()) {
        time_t range_start = (time_t)-1;
        time_t range_end = (time_t)-1;
        if (timerange_to_time_t(tr, &ti.preftime, range_start, range_end, tz) &&
            (preferred_time >= range_start) && (preferred_time < range_end)) {
          earliest_time = range_end;
          break;
        }
      }
      if (earliest_time != (time_t)-1)
        break;
    }
  }

  // Normal weekly schedule: only the day containing preferred_time can match a
  // fixed instant. ti.preftime is already that day's midnight.
  if (earliest_time == (time_t)-1 && !day_overridden) {
    for (auto& tr : days[ti.preftime.tm_wday]) {
      time_t range_start = (time_t)-1;
      time_t range_end = (time_t)-1;
      if (timerange_to_time_t(tr, &ti.preftime, range_start, range_end, tz) &&
          (preferred_time >= range_start) && (preferred_time < range_end)) {
        earliest_time = range_end;
        break;
      }
    }
  }

  // Not valid at preferred_time: it is the next invalid time, whatever the
  // exclusions say.
  if (earliest_time == (time_t)-1)
    return preferred_time;

  // An exclusion that becomes valid within the current day and before the end
  // of the current window cuts it short. The exclusions form no cycle
  // (check_cycle_or_clear_exclusions()), so this recursion always ends.
  time_t next_exclusion = (time_t)-1;
  for (const timeperiod* excluded : _exclusions) {
    time_t valid = excluded->get_next_valid_time(preferred_time,
                                                 notif_timeperiod, tz, logger);
    if ((valid != (time_t)-1) &&
        (((time_t)-1 == next_exclusion) || (valid < next_exclusion)))
      next_exclusion = valid;
  }

  if ((next_exclusion != (time_t)-1) &&
      (next_exclusion < add_round_days_to_midnight(ti.midnight, 1, tz)) &&
      (next_exclusion <= earliest_time))
    return next_exclusion;
  return earliest_time;
}

namespace {

/**
 *  Get the next valid time from timeranges.
 *
 *  @param[in] preferred_time  Preferred time.
 *  @param[in] timeranges      Time ranges.
 *  @param[in] midnight        Day of preferred_time (date fields only).
 *
 *  @return The next valid time found within the day.
 */
time_t get_next_valid_time_in_timeranges(time_t preferred_time,
                                         const timerange_list& timeranges,
                                         const struct tm& midnight,
                                         const absl::TimeZone& tz) {
  time_t earliest_time = (time_t)-1;
  for (auto& tr : timeranges) {
    time_t range_start = (time_t)-1;
    time_t range_end = (time_t)-1;
    if (timerange_to_time_t(tr, &midnight, range_start, range_end, tz)) {
      // Time range is in the future.
      if (range_start >= preferred_time) {
        if ((earliest_time == (time_t)-1) || (range_start < earliest_time))
          earliest_time = range_start;
      }
      // Preferred time is within the range.
      else if (preferred_time < range_end)
        earliest_time = preferred_time;
    }
  }
  return earliest_time;
}

}  // namespace

/**
 *  Get the next valid time within this time period, at or after
 *  preferred_time, without clamping to now (unlike the overload below).
 *
 *  With notif_timeperiod true (notification, negotiation, BAM reporting), a
 *  period with no valid time yields (time_t)-1; with false (scheduling), it
 *  falls back to preferred_time.
 *
 *  @param[in]     preferred_time   The preferred time to check.
 *  @param[in]     notif_timeperiod If called for the notification logic.
 *  @param[in]     tz               Timezone the period is evaluated in.
 *  @param[in]     logger           Logger tracing the search, nullptr for
 *                                  none; passed down to the exclusions.
 *
 *  @return The next valid time, or (time_t)-1 (see notif_timeperiod).
 */
time_t timeperiod::get_next_valid_time(time_t preferred_time,
                                       bool notif_timeperiod,
                                       const absl::TimeZone& tz,
                                       spdlog::logger* logger) const {
  // If no time can be found, the original preferred time will be set
  // in valid_time at the end of the loop.
  time_t original_preferred_time = preferred_time;

  // When the timeperiod has no weekly schedule, a day without an exception is
  // never valid, so the scan below can jump to the next date range occurrence
  // instead of crawling one day at a time. With a weekly schedule a matching
  // day is at most a week away, so the day-by-day scan is kept.
  bool has_weekly = false;
  for (const auto& d : days)
    if (!d.empty()) {
      has_weekly = true;
      break;
    }

  // Without weekly schedule nor exception ("none"), no time is ever valid:
  // skip the one-year scan.
  if (!has_weekly &&
      std::all_of(std::begin(exceptions), std::end(exceptions),
                  [](const auto& list) { return list.empty(); })) {
    time_t valid_time = notif_timeperiod ? (time_t)-1 : original_preferred_time;
    if (logger)
      SPDLOG_LOGGER_TRACE(logger, "get_next_valid_time {} valid_time={}", _name,
                          valid_time);
    return valid_time;
  }

  // Loop through the upcoming year a day at a time.
  time_t earliest_time = (time_t)-1;
  time_info ti;
  ti.preferred_time = preferred_time;
  for (time_t in_one_year = ti.preferred_time + 366 * 24 * 60 * 60;
       (earliest_time == (time_t)-1) && (ti.preferred_time < in_one_year);) {
    // Compute time information.
    set_day(ti, tz);

    // Browse all date range types in precedence order.
    bool skip_this_day = false;
    // Earliest date range that only starts in the future (jump target below).
    time_t next_daterange_start = (time_t)-1;
    // A date range is computed for the current month (month_day, week_day) or
    // year (month_date, month_week_day). One that is over or does not exist
    // there may come back next month: the jump must not go further.
    bool one_range_over = false;
    // A skip interval can push the start of a range past its end. For a range
    // that wraps over the month end ("day 20 - 10 / 6"), that occurrence is
    // the one from the previous month, and the one of this month may still
    // come: no jump is safe, the scan goes on one day at a time.
    bool must_crawl = false;
    for (uint32_t daterange_type = 0;
         daterange_type < DATERANGE_TYPES && earliest_time == (time_t)-1 &&
         !skip_this_day;
         ++daterange_type) {
      // Browse all date ranges of a given type. The earliest valid
      // time found in any date range will be valid.
      for (auto& dr : exceptions[daterange_type]) {
        // Get next range limits and check that we are within bounds.
        time_t daterange_start_time = (time_t)-1;
        time_t daterange_end_time = (time_t)-1;
        if (!daterange_to_time_t(dr, daterange_type, &ti, daterange_start_time,
                                 daterange_end_time, tz)) {
          one_range_over = true;
          continue;
        }
        bool covers_today = ((daterange_start_time == (time_t)-1) ||
                             (daterange_start_time <= ti.midnight)) &&
                            ((daterange_end_time == (time_t)-1) ||
                             (ti.midnight < daterange_end_time));
        if (covers_today) {
          // Only test today. An higher precedence exception might have
          // been skipped because it was not valid on the current day
          // but could be valid tomorrow.
          time_t potential_time = get_next_valid_time_in_timeranges(
              ti.preferred_time, dr.get_timerange(), ti.preftime, tz);

          // Potential time found.
          if (potential_time != (time_t)-1) {
            if ((earliest_time == (time_t)-1) ||
                (potential_time < earliest_time))
              earliest_time = potential_time;
            skip_this_day = false;
          }
          // No valid potential time. As the date range is valid anyhow,
          // skip this day to handle exceptions precedence.
          else {
            skip_this_day = true;
            break;
          }
        }
        // Date range that only starts later: remember the earliest such start.
        else if (daterange_start_time != (time_t)-1 &&
                 daterange_start_time > ti.midnight) {
          if (daterange_end_time != (time_t)-1 &&
              daterange_start_time >= daterange_end_time)
            must_crawl = true;
          else if (next_daterange_start == (time_t)-1 ||
                   daterange_start_time < next_daterange_start)
            next_daterange_start = daterange_start_time;
        } else
          one_range_over = true;
      }
    }

    // Check if we should skip this day.
    if (!skip_this_day) {
      // Try the weekly schedule only if no valid time was found in
      // exceptions for this day.
      if (earliest_time == (time_t)-1) {
        time_t potential_time = get_next_valid_time_in_timeranges(
            ti.preferred_time, this->days[ti.preftime.tm_wday], ti.preftime,
            tz);
        if ((potential_time != (time_t)-1) &&
            ((earliest_time == (time_t)-1) || (potential_time < earliest_time)))
          earliest_time = potential_time;
      }
    }

    // Check exclusions. They form no cycle
    // (check_cycle_or_clear_exclusions()), so
    // this recursion always ends.
    bool skipped = false;
    if (earliest_time != (time_t)-1) {
      time_t max_invalid = (time_t)-1;
      for (const timeperiod* excluded : _exclusions) {
        time_t invalid = excluded->get_next_invalid_time(
            earliest_time, notif_timeperiod, tz, logger);
        if ((invalid != (time_t)-1) &&
            (((time_t)-1 == max_invalid) || (invalid > max_invalid)))
          max_invalid = invalid;
      }
      if ((max_invalid != (time_t)-1) && (max_invalid != earliest_time)) {
        earliest_time = (time_t)-1;
        ti.preferred_time = max_invalid;
        skipped = true;
      }
    }

    // Move on, unless a valid time was found (the loop ends) or an exclusion
    // already advanced preferred_time. With no weekly schedule and nothing
    // valid today, no day is valid before the earliest future start of a date
    // range, nor before the first day of the next month when a range is over:
    // jump there instead of crawling one day at a time (unless must_crawl).
    if (!skipped && earliest_time == (time_t)-1) {
      if (!has_weekly && !skip_this_day && !must_crawl &&
          (one_range_over || next_daterange_start != (time_t)-1)) {
        if (one_range_over) {
          time_t next_month =
              civil_midnight(absl::CivilDay(ti.preftime.tm_year + 1900,
                                            ti.preftime.tm_mon + 2, 1),
                             tz);
          if (next_daterange_start == (time_t)-1 ||
              next_month < next_daterange_start)
            next_daterange_start = next_month;
        }
        ti.preferred_time = next_daterange_start;
      } else
        ti.preferred_time = add_round_days_to_midnight(ti.midnight, 1, tz);
    }
  }

  // If we couldn't find a valid time and this is not for notification, fall
  // back to the original preferred time.
  time_t valid_time = (earliest_time == (time_t)-1 && !notif_timeperiod)
                          ? original_preferred_time
                          : earliest_time;
  if (logger)
    SPDLOG_LOGGER_TRACE(logger, "get_next_valid_time {} valid_time={}", _name,
                        valid_time);
  return valid_time;
}

/**
 *  Given a preferred time, get the next valid time within this time period.
 *
 *  @param[in] pref_time  The preferred time to check.
 *  @param[in] tz         Timezone the period is evaluated in.
 *  @param[in] logger     Logger tracing the search, nullptr for none.
 *
 *  @return The next valid time (at or after now).
 */
time_t timeperiod::get_next_valid_time(time_t pref_time,
                                       const absl::TimeZone& tz,
                                       spdlog::logger* logger) const {
  // Preferred time must be now or in the future.
  time_t preferred_time = std::max(pref_time, time(NULL));

  // First check for possible timeperiod exclusions before getting a
  // valid_time.
  return get_next_valid_time(preferred_time, false, tz, logger);
}

/**
 * @brief Total number of seconds of @p this period within [start, end].
 *
 * Walks the period from valid window to valid window, summing the parts that
 * fall inside the range.
 *
 * @param[in] start_time  Start of the range (inclusive).
 * @param[in] end_time    End of the range (exclusive).
 * @param[in] tz          Timezone the period is evaluated in.
 * @param[in] logger      Logger tracing the searches, nullptr for none.
 *
 * @return The intersected duration in seconds (0 if end precedes start).
 */
uint32_t timeperiod::duration_intersect(time_t start_time,
                                        time_t end_time,
                                        const absl::TimeZone& tz,
                                        spdlog::logger* logger) const {
  if (end_time < start_time)
    return 0;
  uint32_t duration = 0;
  time_t current_end = start_time;
  while (true) {
    time_t current_start = get_next_valid_time(current_end, true, tz, logger);
    if (current_start == (time_t)-1 || current_start > end_time)
      break;
    current_end = get_next_invalid_time(current_start, true, tz, logger);
    // Both searches must agree that current_start is valid; if they do not,
    // move on by one second so that the walk always ends.
    if (current_end != (time_t)-1 && current_end <= current_start) {
      current_end = current_start + 1;
      continue;
    }
    if (current_end == (time_t)-1 || current_end > end_time) {
      duration += static_cast<uint32_t>(end_time - current_start);
      break;
    }
    duration += static_cast<uint32_t>(current_end - current_start);
  }
  return duration;
}

/**
 * @brief Report the exclusions resolve() could not find: each one is counted
 * as an error, and the exception names them all for the caller to log.
 *
 * @param missing Keys of the exclusions not found.
 * @param e[out] Number of errors, increased by the number of missing keys.
 *
 * @throw msg_fmt always, naming the missing exclusions.
 */
void timeperiod::_unresolved_exclusions(const std::vector<std::string>& missing,
                                        uint32_t& e) const {
  e += missing.size();
  throw msg_fmt(
      "Cannot resolve time period '{}': excluded time period(s) '{}' not "
      "defined anywhere",
      _name, fmt::join(missing, "', '"));
}

namespace {
/**
 * @brief Depth-first walk of the exclusions of tp, looking for target.
 *
 * @param tp The timeperiod whose exclusions are walked.
 * @param target The timeperiod looked for.
 * @param[in,out] visited The timeperiods already walked, each one only once.
 *
 * @return true if target is excluded by tp, directly or not.
 */
bool excludes(const timeperiod* tp,
              const timeperiod* target,
              absl::flat_hash_set<const timeperiod*>& visited) {
  for (const timeperiod* excluded : tp->get_exclusions()) {
    if (excluded == target)
      return true;
    if (visited.insert(excluded).second && excludes(excluded, target, visited))
      return true;
  }
  return false;
}
}  // namespace

/**
 * @brief Check that this timeperiod does not exclude itself, directly or
 * through other timeperiods: the searches would never end. If it does, its
 * exclusions are cleared, which breaks the cycle: the other timeperiods of the
 * same cycle are then accepted. To be called on every timeperiod once they
 * are all resolved, since the walk follows the exclusions of the others. The
 * caller reports the error.
 *
 * @return true if this timeperiod does not exclude itself, false if it did and
 * its exclusions were cleared.
 */
bool timeperiod::check_cycle_or_clear_exclusions() {
  absl::flat_hash_set<const timeperiod*> visited;
  if (!excludes(this, this, visited))
    return true;
  _exclusions.clear();
  return false;
}

/**
 * @brief Replace the weekly ranges by those of the configuration.
 *
 * @param array Time ranges of the configuration, from Sunday to Saturday.
 */
void timeperiod::set_days(
    const com::centreon::engine::configuration::DaysArray& array) {
  for (auto& d : days)
    d.clear();

  for (auto& r : array.sunday())
    days[0].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.monday())
    days[1].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.tuesday())
    days[2].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.wednesday())
    days[3].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.thursday())
    days[4].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.friday())
    days[5].emplace_back(r.range_start(), r.range_end());
  for (auto& r : array.saturday())
    days[6].emplace_back(r.range_start(), r.range_end());
}

}  // namespace com::centreon::common::timeperiods
