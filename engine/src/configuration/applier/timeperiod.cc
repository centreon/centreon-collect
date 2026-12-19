/**
 * Copyright 2011-2013,2017-2024 Centreon
 * Copyright 2017 - 2024 Centreon (https://www.centreon.com/)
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

#include "com/centreon/engine/configuration/applier/timeperiod.hh"

#include <spdlog/fmt/ranges.h>

#include "com/centreon/engine/broker.hh"
#include "com/centreon/engine/config.hh"
#include "com/centreon/engine/configuration/applier/state.hh"
#include "com/centreon/engine/deleter/listmember.hh"
#include "com/centreon/engine/exceptions/error.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/logging/logger.hh"
#include "com/centreon/engine/utils.hh"
#include "com/centreon/exceptions/msg_fmt.hh"
#include "common/timeperiods/timeperiod.hh"

using namespace com::centreon::engine;
using namespace com::centreon::common::timeperiods;
using namespace com::centreon::engine::configuration;

/**
 * @brief Add new time period.
 *
 *  @param[in] obj  The new time period to add in the monitoring engine.
 */
void applier::timeperiod::add_object(const configuration::Timeperiod& obj) {
  // Logging.
  config_logger->debug("Creating new time period '{}'.", obj.timeperiod_name());

  if (obj.timeperiod_name().empty() || obj.alias().empty()) {
    throw engine_error() << fmt::format(
        "Could not register time period '{}' (alias '{}'): timeperiod name and "
        "alias must not be empty",
        obj.timeperiod_name(), obj.alias());
  }

  // Check if the timeperiod already exists.
  if (engine::timeperiods.contains(obj.timeperiod_name())) {
    config_logger->error("Error: Timeperiod '{}' has already been defined",
                         obj.timeperiod_name());
    throw engine_error() << fmt::format("Could not register time period '{}'",
                                        obj.timeperiod_name());
  }

  // Add time period to the global configuration set.
  configuration::Timeperiod* c_tp = pb_config.add_timeperiods();
  c_tp->CopyFrom(obj);

  // Create time period.
  auto tp =
      std::make_shared<com::centreon::common::timeperiods::timeperiod>(obj);
  engine::timeperiods.insert({obj.timeperiod_name(), tp});
}

/**
 *  @brief Expand time period.
 *
 *  Time period objects do not need expansion. Therefore this method
 *  does nothing.
 *
 *  @param[in] s  Unused.
 */
void applier::timeperiod::expand_objects(configuration::State& s
                                         [[maybe_unused]]) {}

/**
 *  Modify time period.
 *
 *  @param[in] obj  The time period to modify in the monitoring engine.
 */
void applier::timeperiod::modify_object(
    configuration::Timeperiod* to_modify,
    const configuration::Timeperiod& new_obj) {
  // Logging.
  config_logger->debug("Modifying time period '{}'.",
                       to_modify->timeperiod_name());

  // Find time period object.
  timeperiod_map::iterator it_obj =
      engine::timeperiods.find(to_modify->timeperiod_name());
  if (it_obj == engine::timeperiods.end() || !it_obj->second)
    throw engine_error() << fmt::format(
        "Could not modify non-existing time period object '{}'",
        to_modify->timeperiod_name());

  com::centreon::common::timeperiods::timeperiod* tp(it_obj->second.get());

  // Modify properties.
  if (to_modify->alias() != new_obj.alias()) {
    tp->set_alias(new_obj.alias().empty() ? new_obj.timeperiod_name()
                                          : new_obj.alias());
    to_modify->set_alias(new_obj.alias());
  }

  // Time ranges modified ?
  if (!MessageDifferencer::Equals(to_modify->timeranges(),
                                  new_obj.timeranges())) {
    tp->set_days(new_obj.timeranges());
    to_modify->mutable_timeranges()->CopyFrom(new_obj.timeranges());
  }

  // Exceptions modified ?
  if (!MessageDifferencer::Equals(to_modify->exceptions(),
                                  new_obj.exceptions())) {
    tp->set_exceptions(new_obj.exceptions());
    to_modify->mutable_exceptions()->CopyFrom(new_obj.exceptions());
  }

  // Exclusions modified ? They are applied by resolve_object(), called on
  // every timeperiod after the whole difference is applied.
  if (!MessageDifferencer::Equals(to_modify->exclude(), new_obj.exclude()))
    to_modify->mutable_exclude()->CopyFrom(new_obj.exclude());
}

void applier::timeperiod::remove_object(ssize_t idx) {
  /* obj is the object to remove */
  auto& obj = pb_config.timeperiods()[idx];
  config_logger->debug("Removing time period '{}'.", obj.timeperiod_name());

  // Find time period.
  timeperiod_map::iterator it = engine::timeperiods.find(obj.timeperiod_name());
  if (it != engine::timeperiods.end() && it->second) {
    // Erase time period (will effectively delete the object).
    engine::timeperiods.erase(it);
  }

  // Remove time period from the global configuration set.
  pb_config.mutable_timeperiods()->DeleteSubrange(idx, 1);
}

/**
 *  @brief Resolve a time period object: check its name and bind its exclusions
 *  to the live time periods. Both problems are logged and counted before
 *  throwing, so that a configuration check reports them together.
 *
 *  @param[in]     obj The time period configuration.
 *  @param[in,out] err Warnings and errors counters.
 *
 *  @throw engine_error if the time period does not exist.
 *  @throw msg_fmt if an exclusion is not defined or if the name contains
 *  illegal characters.
 */
void applier::timeperiod::resolve_object(const configuration::Timeperiod& obj,
                                         error_cnt& err) {
  // Logging.
  config_logger->debug("Resolving time period '{}'.", obj.timeperiod_name());

  // Find time period.
  timeperiod_map::iterator it = engine::timeperiods.find(obj.timeperiod_name());
  if (engine::timeperiods.end() == it || !it->second)
    throw engine_error() << "Cannot resolve non-existing "
                         << "time period '" << obj.timeperiod_name() << "'";

  // The library does not know the forbidden characters of Engine.
  const bool illegal_name =
      contains_illegal_object_chars(obj.timeperiod_name().c_str());
  if (illegal_name) {
    config_logger->error(
        "Error: The name of time period '{}' contains one or more illegal "
        "characters.",
        obj.timeperiod_name());
    ++err.config_errors;
  }

  // Throws itself if an exclusion is missing, after counting it.
  it->second->resolve(obj.exclude().data(), engine::timeperiods,
                      err.config_warnings, err.config_errors);

  if (illegal_name)
    throw com::centreon::exceptions::msg_fmt(
        "Cannot resolve time period '{}': illegal characters in its name",
        obj.timeperiod_name());
}

/**
 * @brief Check that no timeperiod excludes itself, directly or through other
 * timeperiods: the searches would never end. To be called once all the
 * timeperiods are resolved. A timeperiod in a cycle has its exclusions
 * cleared, so that the others of the same cycle are accepted and the cycle is
 * reported once.
 *
 * @param[in,out] err Its error count is increased by one per cycle.
 *
 * @throw msg_fmt if a cycle is found, naming the timeperiods whose exclusions
 * were cleared.
 */
void applier::timeperiod::check_cycles_or_clear_exclusions(error_cnt& err) {
  std::vector<std::string_view> cyclic;
  for (auto& [name, tp] : engine::timeperiods) {
    if (!tp->check_cycle_or_clear_exclusions()) {
      SPDLOG_LOGGER_ERROR(config_logger,
                          "Error: time period '{}' excludes itself, its "
                          "exclusions are ignored",
                          name);
      ++err.config_errors;
      cyclic.push_back(name);
    }
  }
  if (!cyclic.empty())
    throw com::centreon::exceptions::msg_fmt(
        "Time period(s) '{}' exclude themselves", fmt::join(cyclic, "', '"));
}
