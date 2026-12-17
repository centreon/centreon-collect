/**
 * Copyright 2011-2026 Centreon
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

#ifndef CCC_TIMEPERIODS_DATERANGE_HH
#define CCC_TIMEPERIODS_DATERANGE_HH

#include <array>
#include <cstdint>
#include <iosfwd>
#include <list>
#include <string_view>

#include "common/timeperiods/timeperiod_types.hh"
#include "common/timeperiods/timerange.hh"

struct timeperiod_struct;

namespace com::centreon::common::timeperiods {
class daterange;
}

using daterange_list = std::list<com::centreon::common::timeperiods::daterange>;

using exception_array = std::array<daterange_list, DATERANGE_TYPES>;

namespace com::centreon::common::timeperiods {

class daterange {
 public:
  enum type_range {
    none = -1,
    calendar_date = 0,
    month_date = 1,
    month_day = 2,
    month_week_day = 3,
    week_day = 4
  };

 private:
  type_range _type;
  int _syear;  // Start year.
  int _smon;   // Start month.
  // Start day of month (may 3rd, last day in feb).
  int _smday;
  int _swday;  // Start day of week (thursday).
  // Start weekday offset (3rd thursday, last monday in jan).
  int _swday_offset;
  int _eyear;
  int _emon;
  int _emday;
  int _ewday;
  int _ewday_offset;
  int _skip_interval;
  timerange_list _timerange;

 public:
  daterange(type_range type,
            int syear,
            int smon,
            int smday,
            int swday,
            int swday_offset,
            int eyear,
            int emon,
            int emday,
            int ewday,
            int ewday_offset,
            int skip_interval,
            const timerange_list& timeranges);

  daterange(type_range type);

  type_range get_type() const { return _type; }
  void set_type(type_range type) { _type = type; }
  int get_syear() const { return _syear; }
  void set_syear(int syear) { _syear = syear; }
  int get_smon() const { return _smon; }
  void set_smon(int smon) { _smon = smon; }
  int get_smday() const { return _smday; }
  void set_smday(int smday) { _smday = smday; }
  int get_swday() const { return _swday; }
  void set_swday(int swday) { _swday = swday; }
  int get_swday_offset() const { return _swday_offset; }
  void set_swday_offset(int swday_offset) { _swday_offset = swday_offset; }
  int get_eyear() const { return _eyear; }
  void set_eyear(int eyear) { _eyear = eyear; }
  int get_emon() const { return _emon; }
  void set_emon(int emon) { _emon = emon; }
  int get_emday() const { return _emday; }
  void set_emday(int emday) { _emday = emday; }
  int get_ewday() const { return _ewday; }
  void set_ewday(int ewday) { _ewday = ewday; }
  int get_ewday_offset() const { return _ewday_offset; }
  void set_ewday_offset(int ewday_offset) { _ewday_offset = ewday_offset; }
  int get_skip_interval() const { return _skip_interval; }
  void set_skip_interval(int skip_interval) { _skip_interval = skip_interval; }
  const timerange_list& get_timerange() const { return _timerange; }
  void set_timerange(const timerange_list& timerange) {
    _timerange = timerange;
  }
  void add_timerange(const timerange& toadd) { _timerange.push_back(toadd); }

  bool operator==(daterange const& obj) const;
  bool operator!=(daterange const& obj2) const;

  static std::string_view get_month_name(uint32_t index);
  static std::string_view get_weekday_name(uint32_t index);
};

std::ostream& operator<<(
    std::ostream& os,
    com::centreon::common::timeperiods::daterange const& obj);

std::ostream& operator<<(std::ostream& os, exception_array const& obj);

}  // namespace com::centreon::common::timeperiods

#endif  // !CCC_TIMEPERIODS_DATERANGE_HH
