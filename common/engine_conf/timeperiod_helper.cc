/**
 * Copyright 2022-2024 Centreon (https://www.centreon.com/)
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
#include "common/engine_conf/timeperiod_helper.hh"

#include <cstdio>
#include <cstring>

#include <absl/strings/ascii.h>
#include <absl/strings/numbers.h>
#include <absl/strings/str_cat.h>
#include <absl/strings/str_split.h>

#include "com/centreon/exceptions/msg_fmt.hh"

using com::centreon::exceptions::msg_fmt;

namespace com::centreon::engine::configuration {

namespace {

/**
 * @brief Convert an English month name to its 0-based index (january = 0).
 *
 * Switches on the first letter to narrow the search to that letter's group
 * (at most three candidates), then compares only within it — faster than a
 * full linear scan or a hash lookup at this size (benchmarked).
 *
 * @param[in]  name  Lowercase month name.
 * @param[out] id    The matched index; only meaningful when true is returned.
 *
 * @return true if @p name is a month name.
 */
bool month_id(std::string_view name, uint32_t& id) {
  if (name.empty())
    return false;
  switch (name[0]) {
    case 'j':
      if (name == "january") {
        id = 0;
        return true;
      }
      if (name == "june") {
        id = 5;
        return true;
      }
      if (name == "july") {
        id = 6;
        return true;
      }
      return false;
    case 'f':
      if (name == "february") {
        id = 1;
        return true;
      }
      return false;
    case 'm':
      if (name == "march") {
        id = 2;
        return true;
      }
      if (name == "may") {
        id = 4;
        return true;
      }
      return false;
    case 'a':
      if (name == "april") {
        id = 3;
        return true;
      }
      if (name == "august") {
        id = 7;
        return true;
      }
      return false;
    case 's':
      if (name == "september") {
        id = 8;
        return true;
      }
      return false;
    case 'o':
      if (name == "october") {
        id = 9;
        return true;
      }
      return false;
    case 'n':
      if (name == "november") {
        id = 10;
        return true;
      }
      return false;
    case 'd':
      if (name == "december") {
        id = 11;
        return true;
      }
      return false;
    default:
      return false;
  }
}

/**
 * @brief Convert an English weekday name to its index (sunday = 0 …
 *        saturday = 6).
 *
 * Same first-letter switch as month_id (at most two candidates per letter).
 *
 * @param[in]  name  Lowercase weekday name.
 * @param[out] id    The matched index; only meaningful when true is returned.
 *
 * @return true if @p name is a weekday name.
 */
bool weekday_id(std::string_view name, uint32_t& id) {
  if (name.empty())
    return false;
  switch (name[0]) {
    case 's':
      if (name == "sunday") {
        id = 0;
        return true;
      }
      if (name == "saturday") {
        id = 6;
        return true;
      }
      return false;
    case 'm':
      if (name == "monday") {
        id = 1;
        return true;
      }
      return false;
    case 't':
      if (name == "tuesday") {
        id = 2;
        return true;
      }
      if (name == "thursday") {
        id = 4;
        return true;
      }
      return false;
    case 'w':
      if (name == "wednesday") {
        id = 3;
        return true;
      }
      return false;
    case 'f':
      if (name == "friday") {
        id = 5;
        return true;
      }
      return false;
    default:
      return false;
  }
}

/**
 * @brief Convert "HH:MM" (with optional surrounding blanks) to seconds since
 *        midnight.
 *
 * @param[in]  text  The time string.
 * @param[out] ret   The resulting number of seconds.
 *
 * @return true on success, false if @p text is not a valid "HH:MM": hours up
 *         to 24, minutes up to 59, and nothing after 24:00.
 */
bool time_to_seconds(std::string_view text, uint64_t& ret) {
  size_t colon = text.find(':');
  if (colon == std::string_view::npos)
    return false;
  std::string_view h = text.substr(0, colon);
  std::string_view m = text.substr(colon + 1);
  uint32_t hours = 0;
  uint32_t minutes = 0;
  if (!absl::SimpleAtoi(h, &hours) || !absl::SimpleAtoi(m, &minutes))
    return false;
  if (hours > 24 || minutes > 59 || (hours == 24 && minutes > 0))
    return false;
  ret = hours * 3600ull + minutes * 60ull;
  return true;
}

/**
 * @brief Get the exceptions list of @p tp matching a date-range type.
 *
 * @param[in,out] tp    Timeperiod whose exceptions are targeted.
 * @param[in]     type  The date-range type.
 *
 * @return The repeated field to append to, or nullptr for an unhandled type.
 */
::google::protobuf::RepeatedPtrField<Daterange>* exception_dest(
    Timeperiod& tp,
    Daterange::TypeRange type) {
  ExceptionArray* ex = tp.mutable_exceptions();
  switch (type) {
    case Daterange::calendar_date:
      return ex->mutable_calendar_date();
    case Daterange::month_date:
      return ex->mutable_month_date();
    case Daterange::month_day:
      return ex->mutable_month_day();
    case Daterange::month_week_day:
      return ex->mutable_month_week_day();
    case Daterange::week_day:
      return ex->mutable_week_day();
    default:
      return nullptr;
  }
}

/**
 * @brief Get the time-range list of a weekday in a DaysArray.
 *
 * @param[in,out] days  The DaysArray holding the seven weekdays.
 * @param[in]     day   Day index, 0 = Sunday … 6 = Saturday.
 *
 * @return The repeated field for that day, or nullptr if @p day is out of
 * range.
 */
::google::protobuf::RepeatedPtrField<Timerange>* weekday_field(DaysArray* days,
                                                               int day) {
  switch (day) {
    case 0:
      return days->mutable_sunday();
    case 1:
      return days->mutable_monday();
    case 2:
      return days->mutable_tuesday();
    case 3:
      return days->mutable_wednesday();
    case 4:
      return days->mutable_thursday();
    case 5:
      return days->mutable_friday();
    case 6:
      return days->mutable_saturday();
    default:
      return nullptr;
  }
}

/**
 * @brief Append an exception to @p tp once its time ranges are parsed.
 *
 * An exception needs at least one time range: unlike a weekday, an empty time
 * part is refused. Nothing is appended on failure.
 *
 * @param[in,out] tp           Timeperiod whose exceptions are appended to.
 * @param[in]     range        The exception, without its time ranges.
 * @param[in]     ranges_text  The time-range part of the line.
 *
 * @return true on success, false on a missing or malformed time range.
 */
bool append_exception(Timeperiod& tp,
                      Daterange&& range,
                      std::string_view ranges_text) {
  if (!parse_timeranges(ranges_text, range.mutable_timerange()) ||
      range.timerange().empty())
    return false;
  exception_dest(tp, range.type())->Add(std::move(range));
  return true;
}

/**
 * @brief Parse a calendar-date exception line and append it to @p tp.
 *
 * Handles "2009-08-11", an optional end date ("… - 2009-08-20") and an optional
 * skip interval ("… / 2"). As in Nagios, a date without end date ends on its
 * start day, even with a skip interval: "2009-08-11 / 2" is stored as a single
 * day, and the timeperiods library reads a single day with a skip interval
 * greater than 1 as a range without end.
 *
 * @param[in,out] tp    Timeperiod whose exceptions are appended to.
 * @param[in]     line  The full exception line (date part + time-range part).
 *
 * @return true if @p line is a calendar-date exception, false otherwise.
 */
bool add_calendar_date(Timeperiod& tp, const std::string& line) {
  int pos = 0;
  uint32_t year_start = 0, month_start = 0, month_day_start = 0;
  uint32_t year_end = 0, month_end = 0, month_day_end = 0;
  uint32_t skip_interval = 0;

  if (sscanf(line.c_str(), "%4u-%2u-%2u - %4u-%2u-%2u / %9u %n", &year_start,
             &month_start, &month_day_start, &year_end, &month_end,
             &month_day_end, &skip_interval, &pos) == 7 ||
      sscanf(line.c_str(), "%4u-%2u-%2u - %4u-%2u-%2u %n", &year_start,
             &month_start, &month_day_start, &year_end, &month_end,
             &month_day_end, &pos) == 6)
    ;
  else if (sscanf(line.c_str(), "%4u-%2u-%2u / %9u %n", &year_start,
                  &month_start, &month_day_start, &skip_interval, &pos) == 4 ||
           sscanf(line.c_str(), "%4u-%2u-%2u %n", &year_start, &month_start,
                  &month_day_start, &pos) == 3) {
    year_end = year_start;
    month_end = month_start;
    month_day_end = month_day_start;
  } else
    return false;

  Daterange range;
  range.set_type(Daterange::calendar_date);
  range.set_syear(year_start);
  range.set_smon(static_cast<int>(month_start) - 1);  // 0-based month.
  range.set_smday(month_day_start);
  range.set_eyear(year_end);
  range.set_emon(static_cast<int>(month_end) - 1);
  range.set_emday(month_day_end);
  range.set_skip_interval(skip_interval);
  return append_exception(tp, std::move(range),
                          std::string_view(line).substr(pos));
}

/**
 * @brief Parse a non-calendar exception line and append it to @p tp.
 *
 * Recognises the month_date, month_day, month_week_day and week_day grammars
 * (e.g. "monday 4 january", "day 3", "thursday 2 - 4", "february 1 - march
 * 15"), each with an optional skip interval.
 *
 * @param[in,out] tp    Timeperiod whose exceptions are appended to.
 * @param[in]     line  The full exception line (date part + time-range part).
 *
 * @return true if @p line matched one of the grammars, false otherwise.
 */
bool add_other_date(Timeperiod& tp, const std::string& line) {
  if (line.size() > 1024)
    return false;

  int pos = 0;
  Daterange::TypeRange type = Daterange::none;
  uint32_t month_start = 0, month_end = 0;
  int month_day_start = 0, month_day_end = 0;
  uint32_t skip_interval = 0;
  uint32_t week_day_start = 0, week_day_end = 0;
  int week_day_start_offset = 0, week_day_end_offset = 0;
  char buffer[4][1024];

  if (sscanf(line.c_str(),
             "%1023[a-z] %9d %1023[a-z] - %1023[a-z] %9d %1023[a-z] / %9u %n",
             buffer[0], &week_day_start_offset, buffer[1], buffer[2],
             &week_day_end_offset, buffer[3], &skip_interval, &pos) == 7) {
    // wednesday 1 january - thursday 2 july / 3
    if (weekday_id(buffer[0], week_day_start) &&
        month_id(buffer[1], month_start) &&
        weekday_id(buffer[2], week_day_end) && month_id(buffer[3], month_end))
      type = Daterange::month_week_day;
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d - %1023[a-z] %9d / %9u %n",
                    buffer[0], &month_day_start, buffer[1], &month_day_end,
                    &skip_interval, &pos) == 5) {
    // monday 2 - thursday 3 / 2
    if (weekday_id(buffer[0], week_day_start) &&
        weekday_id(buffer[1], week_day_end)) {
      week_day_start_offset = month_day_start;
      week_day_end_offset = month_day_end;
      type = Daterange::week_day;
    }
    // february 1 - march 15 / 3
    else if (month_id(buffer[0], month_start) && month_id(buffer[1], month_end))
      type = Daterange::month_date;
    // day 4 - 6 / 2
    else if (!strcmp(buffer[0], "day") && !strcmp(buffer[1], "day"))
      type = Daterange::month_day;
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d - %9d / %9u %n", buffer[0],
                    &month_day_start, &month_day_end, &skip_interval,
                    &pos) == 4) {
    // thursday 2 - 4 / 2
    if (weekday_id(buffer[0], week_day_start)) {
      week_day_start_offset = month_day_start;
      week_day_end = week_day_start;
      week_day_end_offset = month_day_end;
      type = Daterange::week_day;
    }
    // february 3 - 5 / 2
    else if (month_id(buffer[0], month_start)) {
      month_end = month_start;
      type = Daterange::month_date;
    }
    // day 1 - 4 / 2
    else if (!strcmp(buffer[0], "day"))
      type = Daterange::month_day;
  } else if (sscanf(line.c_str(),
                    "%1023[a-z] %9d %1023[a-z] - %1023[a-z] %9d %1023[a-z] %n",
                    buffer[0], &week_day_start_offset, buffer[1], buffer[2],
                    &week_day_end_offset, buffer[3], &pos) == 6) {
    // wednesday 1 january - thursday 2 july
    if (weekday_id(buffer[0], week_day_start) &&
        month_id(buffer[1], month_start) &&
        weekday_id(buffer[2], week_day_end) && month_id(buffer[3], month_end))
      type = Daterange::month_week_day;
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d - %9d %n", buffer[0],
                    &month_day_start, &month_day_end, &pos) == 3) {
    // thursday 2 - 4
    if (weekday_id(buffer[0], week_day_start)) {
      week_day_start_offset = month_day_start;
      week_day_end = week_day_start;
      week_day_end_offset = month_day_end;
      type = Daterange::week_day;
    }
    // february 3 - 5
    else if (month_id(buffer[0], month_start)) {
      month_end = month_start;
      type = Daterange::month_date;
    }
    // day 1 - 4
    else if (!strcmp(buffer[0], "day"))
      type = Daterange::month_day;
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d - %1023[a-z] %9d %n",
                    buffer[0], &month_day_start, buffer[1], &month_day_end,
                    &pos) == 4) {
    // monday 2 - thursday 3
    if (weekday_id(buffer[0], week_day_start) &&
        weekday_id(buffer[1], week_day_end)) {
      week_day_start_offset = month_day_start;
      week_day_end_offset = month_day_end;
      type = Daterange::week_day;
    }
    // february 1 - march 15
    else if (month_id(buffer[0], month_start) && month_id(buffer[1], month_end))
      type = Daterange::month_date;
    // day 1 - day 5
    else if (!strcmp(buffer[0], "day") && !strcmp(buffer[1], "day"))
      type = Daterange::month_day;
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d %1023[a-z] %n", buffer[0],
                    &week_day_start_offset, buffer[1], &pos) == 3) {
    // thursday 3 february
    if (weekday_id(buffer[0], week_day_start) &&
        month_id(buffer[1], month_start)) {
      month_end = month_start;
      week_day_end = week_day_start;
      week_day_end_offset = week_day_start_offset;
      type = Daterange::month_week_day;
    }
  } else if (sscanf(line.c_str(), "%1023[a-z] %9d %n", buffer[0],
                    &month_day_start, &pos) == 2) {
    // thursday 2
    if (weekday_id(buffer[0], week_day_start)) {
      week_day_start_offset = month_day_start;
      week_day_end = week_day_start;
      week_day_end_offset = week_day_start_offset;
      type = Daterange::week_day;
    }
    // february 3
    else if (month_id(buffer[0], month_start)) {
      month_end = month_start;
      month_day_end = month_day_start;
      type = Daterange::month_date;
    }
    // day 1
    else if (!strcmp(buffer[0], "day")) {
      month_day_end = month_day_start;
      type = Daterange::month_day;
    }
  }

  if (type == Daterange::none)
    return false;

  Daterange range;
  range.set_type(type);
  if (type == Daterange::month_day) {
    range.set_smday(month_day_start);
    range.set_emday(month_day_end);
  } else if (type == Daterange::month_week_day) {
    range.set_smon(month_start);
    range.set_swday(week_day_start);
    range.set_swday_offset(week_day_start_offset);
    range.set_emon(month_end);
    range.set_ewday(week_day_end);
    range.set_ewday_offset(week_day_end_offset);
  } else if (type == Daterange::week_day) {
    range.set_swday(week_day_start);
    range.set_swday_offset(week_day_start_offset);
    range.set_ewday(week_day_end);
    range.set_ewday_offset(week_day_end_offset);
  } else if (type == Daterange::month_date) {
    range.set_smon(month_start);
    range.set_smday(month_day_start);
    range.set_emon(month_end);
    range.set_emday(month_day_end);
  }
  range.set_skip_interval(skip_interval);
  return append_exception(tp, std::move(range),
                          std::string_view(line).substr(pos));
}

}  // namespace

/**
 * @brief Parse time ranges, e.g. "09:00-17:00,19:00-21:00".
 *
 * Blanks, carriage returns and line feeds are accepted around the ranges and
 * around their bounds ("08:00 - 12:00\r"). An empty or blank text is valid and
 * yields no range. Nothing is appended on failure.
 *
 * @param[in]  text  Comma-separated ranges.
 * @param[out] out   Repeated field the ranges are appended to, as
 *                   {range_start, range_end} in seconds since midnight.
 *
 * @return true on success, false on a malformed range.
 */
bool parse_timeranges(std::string_view text,
                      google::protobuf::RepeatedPtrField<Timerange>* out) {
  if (absl::StripAsciiWhitespace(text).empty())
    return true;
  google::protobuf::RepeatedPtrField<Timerange> parsed;
  for (std::string_view t : absl::StrSplit(text, ',')) {
    size_t dash = t.find('-');
    if (dash == std::string_view::npos)
      return false;
    uint64_t start = 0;
    uint64_t end = 0;
    if (!time_to_seconds(t.substr(0, dash), start) ||
        !time_to_seconds(t.substr(dash + 1), end))
      return false;
    Timerange* tr = parsed.Add();
    tr->set_range_start(start);
    tr->set_range_end(end);
  }
  out->MergeFrom(parsed);
  return true;
}

/**
 * @brief Add a timeperiod directive to @p tp: the time ranges of a weekday,
 * or an exception.
 *
 * This is the grammar of the Engine configuration files, where @p key is the
 * first word of the line and @p value the rest of it: "monday 09:00-17:00",
 * "monday 3 09:00-17:00", "2009-08-11 / 2 00:00-24:00", "day 3 - 5 ...". It
 * also takes the timeperiods of the BAM tables, given as a weekday name and
 * its ranges, or as the date-range and time-range columns of an exception
 * ("monday 4 january", "01:00-11:00"): the two parts are joined as one line.
 *
 * @param[in,out] tp     Timeperiod to fill.
 * @param[in]     key    A weekday name, or the beginning of an exception.
 * @param[in]     value  The time ranges of the weekday, or the rest of the
 *                       exception.
 *
 * @return true on success, false if the directive cannot be parsed.
 */
bool add_timeperiod_directive(Timeperiod& tp,
                              std::string_view key,
                              std::string_view value) {
  uint32_t day;
  if (weekday_id(key, day) &&
      parse_timeranges(value, weekday_field(tp.mutable_timeranges(), day)))
    return true;
  // Not a weekday with time ranges: "monday 3 09:00-17:00" is an exception
  // whose key is a weekday.
  std::string line = absl::StrCat(key, " ", value);
  return add_calendar_date(tp, line) || add_other_date(tp, line);
}

/**
 * @brief Constructor from a Timeperiod object.
 *
 * @param obj The Timeperiod object on which this helper works. The helper is
 * not the owner of this object.
 */
timeperiod_helper::timeperiod_helper(Timeperiod* obj)
    : message_helper(object_type::timeperiod,
                     obj,
                     {},
                     Timeperiod::descriptor()->field_count()) {
  obj->mutable_obj()->set_register_(true);
}

/**
 * @brief For several keys, the parser of Timeperiod objects has a particular
 *        behavior. These behaviors are handled here.
 * @param key The key to parse.
 * @param value The value corresponding to the key
 */
bool timeperiod_helper::hook(std::string_view key, std::string_view value) {
  Timeperiod* obj = static_cast<Timeperiod*>(mut_obj());
  key = validate_key(key);
  if (key == "exclude") {
    fill_string_group(obj->mutable_exclude(), value);
    return true;
  }
  return add_timeperiod_directive(*obj, key, value);
}

/**
 * @brief Check the validity of the Timeperiod object.
 *
 * @param err An error counter.
 */
void timeperiod_helper::check_validity(error_cnt& err) const {
  const Timeperiod* o = static_cast<const Timeperiod*>(obj());

  if (o->timeperiod_name().empty()) {
    err.config_errors++;
    throw msg_fmt("Time period has no name (property 'timeperiod_name')");
  }
}

std::string daterange_to_str(const Daterange& dr) {
  static const std::array<std::string_view, 7> days{
      "sunday",   "monday", "tuesday", "wednesday",
      "thursday", "friday", "saturday"};
  static const std::array<std::string_view, 12> months{
      "january", "february", "march",     "april",   "may",      "june",
      "july",    "august",   "september", "october", "november", "december"};
  std::string retval;
  switch (dr.type()) {
    case Daterange_TypeRange_calendar_date: {
      std::string retval = fmt::format("{:02}-{:02}-{:02}", dr.syear(),
                                       dr.smon() + 1, dr.smday());
      if (dr.syear() != dr.eyear() || dr.smon() != dr.emon() ||
          dr.smday() != dr.emday())
        retval = fmt::format("{} - {:02}-{:02}-{:02} / {}", retval, dr.eyear(),
                             dr.emon() + 1, dr.emday(), dr.skip_interval());
    } break;
    case Daterange_TypeRange_month_date: {
      retval = fmt::format("{} {}", months[dr.smon()], dr.smday());
      if (dr.smon() != dr.emon())
        retval =
            fmt::format("{} - {} {}", retval, months[dr.emon()], dr.emday());
      else if (dr.smday() != dr.emday())
        retval = fmt::format("{} - {}", retval, dr.emday());
      if (dr.skip_interval())
        retval = fmt::format("{} / {}", retval, dr.skip_interval());
    } break;
    case Daterange_TypeRange_month_day: {
      retval = fmt::format("day {}", dr.smday());
      if (dr.smday() != dr.emday())
        retval = fmt::format("{} - {}", retval, dr.emday());
      if (dr.skip_interval())
        retval = fmt::format("{} / {}", retval, dr.skip_interval());
    } break;
    case Daterange_TypeRange_month_week_day: {
      retval = fmt::format("{} {} {}", days[dr.swday()], dr.swday_offset(),
                           months[dr.smon()]);
      if (dr.swday() != dr.ewday() || dr.swday_offset() != dr.ewday_offset() ||
          dr.smon() != dr.emon())
        retval = fmt::format("{} - {} {} {}", retval, days[dr.ewday()],
                             dr.ewday_offset(), months[dr.emon()]);
      if (dr.skip_interval())
        retval = fmt::format("{} / {}", dr.skip_interval());
    } break;
    case Daterange_TypeRange_week_day: {
      retval = fmt::format("{} {}", days[dr.swday()], dr.swday_offset());
      if (dr.swday() != dr.ewday() || dr.swday_offset() != dr.ewday_offset())
        retval = fmt::format("{} - {} {}", retval, days[dr.ewday()],
                             dr.ewday_offset());
      if (dr.skip_interval())
        retval = fmt::format("{} / {}", retval, dr.skip_interval());
    } break;
    default:
      assert("should not arrive" == nullptr);
  }
  std::vector<std::string> timeranges_str;
  for (auto& t : dr.timerange()) {
    uint32_t start_hours(t.range_start() / 3600);
    uint32_t start_minutes((t.range_start() % 3600) / 60);
    uint32_t end_hours(t.range_end() / 3600);
    uint32_t end_minutes((t.range_end() % 3600) / 60);
    timeranges_str.emplace_back(fmt::format("{:02}:{:02}-{:02}:{:02}",
                                            start_hours, start_minutes,
                                            end_hours, end_minutes));
  }
  retval = fmt::format("{} {}", retval, fmt::join(timeranges_str, ", "));
  return retval;
}

}  // namespace com::centreon::engine::configuration
