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
#ifndef CCC_TIMEPERIODS_TIMEPERIOD_HH
#define CCC_TIMEPERIODS_TIMEPERIOD_HH

#include <iterator>
#include <type_traits>

#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "common/engine_conf/timeperiod_helper.hh"
#include "common/timeperiods/daterange.hh"
#include "common/timeperiods/timezone.hh"

namespace spdlog {
class logger;
}

namespace com::centreon::common::timeperiods {

namespace detail {
/* True when Keys can be iterated and each of its elements can be looked up
 * in Map with find(): what timeperiod::resolve() needs from its arguments.
 * To be replaced by a concept once Linux builds use C++20. */
template <typename Keys, typename Map, typename = void>
struct are_keys_of : std::false_type {};

template <typename Keys, typename Map>
struct are_keys_of<Keys,
                   Map,
                   std::void_t<decltype(std::declval<const Map&>().find(
                       *std::begin(std::declval<const Keys&>())))>>
    : std::true_type {};
}  // namespace detail

class timeperiod {
  std::string _name;
  std::string _alias;
  /* Excluded timeperiods, filled by resolve() with those it found. Not owned:
   * they belong to the map given to resolve(), which is called again after
   * every change of this map. The searches assume they form no cycle, which
   * check_cycle_or_clear_exclusions() guarantees once all the timeperiods
   * are resolved.
   */
  std::vector<const timeperiod*> _exclusions;

  void _unresolved_exclusions(const std::vector<std::string>& missing,
                              uint32_t& e) const;

 public:
  timeperiod(const com::centreon::engine::configuration::Timeperiod& obj);
  void set_exceptions(
      const com::centreon::engine::configuration::ExceptionArray& array);
  void set_days(const com::centreon::engine::configuration::DaysArray& array);

  std::string const& get_name() const { return _name; };
  void set_name(const std::string& name);
  const std::string& get_alias() const { return _alias; };
  void set_alias(const std::string& alias);
  const std::vector<const timeperiod*>& get_exclusions() const {
    return _exclusions;
  }
  std::vector<const timeperiod*>& get_exclusions() { return _exclusions; }
  /* The searches below log nothing unless the caller gives them a logger,
   * which they only use during the call. */
  bool check_time_against_period(time_t test_time,
                                 const absl::TimeZone& tz = local_timezone(),
                                 spdlog::logger* logger = nullptr) const;
  bool check_time_against_period_for_notif(
      time_t test_time,
      const absl::TimeZone& tz = local_timezone(),
      spdlog::logger* logger = nullptr) const;
  time_t get_next_valid_time(time_t preferred_time,
                             const absl::TimeZone& tz = local_timezone(),
                             spdlog::logger* logger = nullptr) const;

  time_t get_next_valid_time(time_t preferred_time,
                             bool notif_timeperiod,
                             const absl::TimeZone& tz = local_timezone(),
                             spdlog::logger* logger = nullptr) const;

  time_t get_next_invalid_time(time_t preferred_time,
                               bool notif_timeperiod,
                               const absl::TimeZone& tz = local_timezone(),
                               spdlog::logger* logger = nullptr) const;
  uint32_t duration_intersect(time_t start_time,
                              time_t end_time,
                              const absl::TimeZone& tz = local_timezone(),
                              spdlog::logger* logger = nullptr) const;

  template <typename Keys, typename Map>
  void resolve(const Keys& exclusions,
               const Map& all,
               uint32_t& w,
               uint32_t& e);
  bool check_cycle_or_clear_exclusions();

  bool operator==(timeperiod const& obj) noexcept;
  bool operator!=(timeperiod const& obj) noexcept;

  days_array days;
  exception_array exceptions;
};

/**
 * @brief Resolve the exclusions: each key is looked up in all, the timeperiods
 * found replace the current exclusions and the others are counted as errors
 * and named in the exception; the library logs nothing, the caller does. The
 * key is the one the caller indexes its timeperiods with (the name for Engine,
 * the id for BAM): the library does not index them.
 *
 * @param exclusions Keys of the excluded timeperiods: any iterable whose
 * elements can be looked up in all (a protobuf repeated field of names, a
 * vector of ids...), so the caller does not copy them.
 * @param all The timeperiods the keys refer to; its mapped values are smart
 * pointers to timeperiods. The exclusions point into it, so resolve() must be
 * called again after every change of it.
 * @param w[out] Number of warnings produced during this resolution.
 * @param e[out] Number of errors produced during this resolution.
 *
 * @throw msg_fmt if an exclusion is not found; the timeperiod then keeps the
 * exclusions found, and ignores the others.
 */
template <typename Keys, typename Map>
void timeperiod::resolve(const Keys& exclusions,
                         const Map& all,
                         uint32_t& w [[maybe_unused]],
                         uint32_t& e) {
  static_assert(detail::are_keys_of<Keys, Map>::value,
                "resolve(): exclusions must be an iterable of keys of all");
  _exclusions.clear();
  std::vector<std::string> missing;
  for (const auto& key : exclusions) {
    auto found = all.find(key);
    if (found == all.end() || !found->second)
      missing.push_back(absl::StrCat(key));
    else
      _exclusions.push_back(found->second.get());
  }
  if (!missing.empty())
    _unresolved_exclusions(missing, e);
}

time_t add_round_days_to_midnight(time_t midnight,
                                  int days,
                                  const absl::TimeZone& tz = local_timezone());

}  // namespace com::centreon::common::timeperiods

#endif  // !CCC_TIMEPERIODS_TIMEPERIOD_HH
