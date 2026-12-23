/**
 * Copyright 2026 Centreon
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
#include "common/timeperiods/timezone.hh"

#include <string_view>

#include "absl/time/clock.h"

namespace com::centreon::common::timeperiods {

/**
 * @brief The daemon's local timezone, resolved once.
 *
 * absl::LocalTimeZone() looks the TZ variable up and loads the zone on every
 * call (about 50 ns), and it is the default of every timeperiod computation.
 * Neither Engine nor Broker changes TZ while running (Engine refuses to change
 * use_timezone on reload), so the first answer stays right.
 *
 * @return The local timezone.
 */
const absl::TimeZone& local_timezone() {
  static const absl::TimeZone local = absl::LocalTimeZone();
  return local;
}

/**
 * @brief Convert an engine timezone directive into an immutable absl::TimeZone.
 *
 * The returned zone is meant to be passed as the per-call timezone parameter of
 * the timeperiods library, replacing the former process-global setenv/tzset
 * approach. The configuration stores timezones in the TZ environment form,
 * usually with a leading ':' (e.g. ":Europe/Paris"); absl::LoadTimeZone wants
 * the bare IANA name. An empty directive (the common case) means "use the
 * daemon's local timezone". A name that cannot be loaded gives nothing: the
 * caller chooses the fallback and reports it.
 *
 * @param name The timezone directive (possibly empty, possibly ":"-prefixed).
 *
 * @return The matching timezone, the local one for an empty directive, or
 * std::nullopt if the name cannot be loaded.
 */
std::optional<absl::TimeZone> string_to_timezone(const std::string& name) {
  if (name.empty())
    return local_timezone();

  std::string_view bare = name;
  if (bare.front() == ':')
    bare.remove_prefix(1);
  absl::TimeZone tz;
  if (absl::LoadTimeZone(bare, &tz))
    return tz;
  return std::nullopt;
}

}  // namespace com::centreon::common::timeperiods
