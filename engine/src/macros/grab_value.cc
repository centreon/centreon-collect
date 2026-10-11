/**
 * Copyright 1999-2010 Ethan Galstad
 * Copyright 2011-2026 Centreon
 *
 * This file is part of Centreon Engine.
 *
 * Centreon Engine is free software: you can redistribute it and/or
 * modify it under the terms of the GNU General Public License version 2
 * as published by the Free Software Foundation.
 *
 * Centreon Engine is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Centreon Engine. If not, see
 * <http://www.gnu.org/licenses/>.
 */

#include "com/centreon/engine/macros/grab_value.hh"

#include <absl/strings/match.h>

#include "com/centreon/engine/configuration/applier/state.hh"
#include "com/centreon/engine/globals.hh"
#include "com/centreon/engine/logging/logger.hh"
#include "com/centreon/engine/macros.hh"
#include "com/centreon/engine/macros/descriptors.hh"
#include "com/centreon/engine/macros/process.hh"
#include "com/centreon/engine/string.hh"

using namespace com::centreon::engine;
using namespace com::centreon::engine::configuration::applier;
using namespace com::centreon::engine::logging;
using com::centreon::engine::macros::descriptor;
using com::centreon::engine::macros::family;
using com::centreon::engine::macros::find_descriptor;
using com::centreon::engine::macros::macro_target;

/**
 *  Build the target of a macro computed on one object.
 *
 *  @param[in] obj The object.
 *
 *  @return The target.
 */
static macro_target target_of(com::centreon::engine::host* obj) {
  macro_target retval;
  retval.hst = obj;
  return retval;
}

static macro_target target_of(com::centreon::engine::service* obj) {
  macro_target retval;
  retval.svc = obj;
  return retval;
}

static macro_target target_of(com::centreon::engine::contact* obj) {
  macro_target retval;
  retval.cntct = obj;
  return retval;
}

static macro_target target_of(com::centreon::engine::hostgroup* obj) {
  macro_target retval;
  retval.hg = obj;
  return retval;
}

static macro_target target_of(com::centreon::engine::servicegroup* obj) {
  macro_target retval;
  retval.sg = obj;
  return retval;
}

static macro_target target_of(com::centreon::engine::contactgroup* obj) {
  macro_target retval;
  retval.cg = obj;
  return retval;
}

/**
 *  The raw pointer of a map value.
 */
template <typename T>
static T* ptr_of(T* p) {
  return p;
}

template <typename P>
static auto* ptr_of(const P& p) {
  return p.get();
}

/**
 *  Find an object by its key.
 *
 *  @param[in] map The objects.
 *  @param[in] key The key of the object.
 *
 *  @return The object, nullptr if not found.
 */
template <typename Map, typename Key>
static auto find_object(const Map& map, const Key& key)
    -> decltype(ptr_of(map.begin()->second)) {
  auto it = map.find(key);
  if (it == map.end())
    return nullptr;
  return ptr_of(it->second);
}

namespace {
/**
 * @brief The differences between the macros computed on objects. They are
 * kept as they are, for compatibility.
 */
struct policy {
  /* In a group, true to skip every empty value, false to skip only the
   * leading ones. */
  bool skip_all_empty;
  /* $X:h$ of a service macro is the servicegroup h with an empty separator
   * instead of an error. */
  bool host_only_is_group;
  /* $X::s$ of a contact macro is the contact of the context instead of an
   * error. */
  bool empty_name_is_context;
};

/* The standard macros ($HOSTNAME$...). */
constexpr policy standard_policy{false, false, false};
/* The custom macros ($_HOSTFOO$...). */
constexpr policy custom_policy{true, true, false};
/* The $CONTACTADDRESSn$ macros. */
constexpr policy contact_address_policy{true, false, true};
}  // namespace

/**
 *  The name of the kind of objects a family of macros is computed on.
 *
 *  @param[in] fam The family.
 *
 *  @return Its name ("host"...).
 */
static std::string_view family_name(family fam) {
  switch (fam) {
    case family::host:
      return "host";
    case family::hostgroup:
      return "hostgroup";
    case family::service:
      return "service";
    case family::servicegroup:
      return "servicegroup";
    case family::contact:
      return "contact";
    case family::contactgroup:
      return "contactgroup";
    default:
      return "object";
  }
}

/**
 *  Concatenate the values of the members of a group.
 *
 *  @param[in]  members        The members of the group.
 *  @param[in]  separator      The separator between two values.
 *  @param[in]  skip_all_empty True to skip every empty value, false to skip
 *                             only the leading ones.
 *  @param[in]  value          Computes a value on a member (see resolve()).
 *
 *  @return The concatenated values.
 */
template <typename Members, typename Value>
static std::string concatenate(const Members& members,
                               std::string_view separator,
                               bool skip_all_empty,
                               const Value& value) {
  std::string retval;
  for (auto& [name, member] : members) {
    if (!member)
      continue;
    std::string member_value = value(target_of(ptr_of(member)));
    if (skip_all_empty && member_value.empty())
      continue;
    if (retval.empty())
      retval = std::move(member_value);
    else {
      retval.append(separator);
      retval.append(member_value);
    }
  }
  return retval;
}

/**
 *  Compute a macro on the objects it designates: the object of the context
 *  ($X$), a named object ($X:name$, $X:host:service$) or the members of a
 *  group ($X:group:separator$). The reason of a failure is logged.
 *
 *  @param[in]  mac    The macros, with the objects of the context.
 *  @param[in]  name   The macro name, for the logs.
 *  @param[in]  fam    The kind of object the macro is computed on.
 *  @param[in]  arg1   Argument 1.
 *  @param[in]  arg2   Argument 2.
 *  @param[in]  pol    The policy of the macro.
 *  @param[in]  value  Computes the value on one object, as
 *                     std::string(const macro_target&). A template parameter
 *                     rather than a function reference, so that it is
 *                     inlined.
 *  @param[out] output The value of the macro.
 *
 *  @return OK on success.
 */
template <typename Value>
static int resolve(nagios_macros* mac,
                   std::string_view name,
                   family fam,
                   std::string_view arg1,
                   std::string_view arg2,
                   const policy& pol,
                   const Value& value,
                   std::string& output) {
  /* The object of the context, or the object called object_name. */
  auto single = [&](auto* obj, family kind,
                    std::string_view object_name) -> int {
    if (!obj) {
      if (object_name.empty())
        macros_logger->debug("macro {}: no {} in the context", name,
                             family_name(kind));
      else
        macros_logger->debug("macro {}: {} '{}' not found", name,
                             family_name(kind), object_name);
      return ERROR;
    }
    output = value(target_of(obj));
    return OK;
  };
  /* The members of the group called arg1. */
  auto group = [&](auto* grp, family kind, const auto& members) -> int {
    if (!grp) {
      macros_logger->debug("macro {}: {} '{}' not found", name,
                           family_name(kind), arg1);
      return ERROR;
    }
    output = concatenate(members(*grp), arg2, pol.skip_all_empty, value);
    return OK;
  };

  switch (fam) {
    case family::host:
      if (!arg2.empty())
        return group(find_object(hostgroup::hostgroups, arg1),
                     family::hostgroup,
                     [](const hostgroup& hg) -> auto& { return hg.members; });
      if (arg1.empty())
        return single(mac->host_ptr, family::host, arg1);
      return single(find_object(host::hosts, arg1), family::host, arg1);

    case family::hostgroup:
      if (arg1.empty())
        return single(mac->hostgroup_ptr, family::hostgroup, arg1);
      return single(find_object(hostgroup::hostgroups, arg1), family::hostgroup,
                    arg1);

    case family::service: {
      if (arg1.empty()) {
        if (arg2.empty())
          return single(mac->service_ptr, family::service, arg1);
        if (!mac->host_ptr)
          return single(mac->host_ptr, family::host, arg1);
        service* svc = find_object(
            service::services,
            std::make_pair(std::string_view(mac->host_ptr->name()), arg2));
        if (!svc) {
          macros_logger->debug("macro {}: service '{}/{}' not found", name,
                               mac->host_ptr->name(), arg2);
          return ERROR;
        }
        output = value(target_of(svc));
        return OK;
      }
      if (arg2.empty() && !pol.host_only_is_group) {
        macros_logger->debug(
            "macro {}: a service description or a servicegroup separator is "
            "expected after '{}'",
            name, arg1);
        return ERROR;
      }
      if (service* svc =
              find_object(service::services, std::make_pair(arg1, arg2))) {
        output = value(target_of(svc));
        return OK;
      }
      if (servicegroup* sg = find_object(servicegroup::servicegroups, arg1))
        return group(sg, family::servicegroup,
                     [](const servicegroup& g) -> auto& { return g.members; });
      macros_logger->debug(
          "macro {}: neither service '{}/{}' nor servicegroup '{}' found", name,
          arg1, arg2, arg1);
      return ERROR;
    }

    case family::servicegroup:
      return single(find_object(servicegroup::servicegroups, arg1),
                    family::servicegroup, arg1);

    case family::contact:
      if (arg1.empty() && (arg2.empty() || pol.empty_name_is_context))
        return single(mac->contact_ptr, family::contact, arg1);
      if (!arg2.empty())
        return group(find_object(contactgroup::contactgroups, arg1),
                     family::contactgroup, [](const contactgroup& cg) -> auto& {
                       return cg.get_members();
                     });
      return single(find_object(contact::contacts, arg1), family::contact,
                    arg1);

    case family::contactgroup:
      return single(find_object(contactgroup::contactgroups, arg1),
                    family::contactgroup, arg1);

    default:
      return ERROR;
  }
}

/**
 *  Get a custom macro ($_HOSTFOO$, $_SERVICEFOO$, $_CONTACTFOO$). A missing
 *  variable gives an empty value and is logged.
 *
 *  @param[in]  mac        Macro object.
 *  @param[in]  macro_name The macro name, without its arguments.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *
 *  @return OK on success.
 */
/**
 * Recursively resolve macros within a custom macro value.
 * Tracks depth to prevent infinite recursion, calls process_macros_r,
 * then restores the previous state.
 */
static void resolve_custom_macro_value(nagios_macros* mac,
                                       std::string& output) {
  if (!mac)
    return;
  if (output.empty() || output.find('$') == std::string::npos)
    return;
  if (mac->custom_macro_recursion_depth >= MAX_CUSTOM_MACRO_RECURSION_DEPTH)
    return;

  mac->custom_macro_recursion_depth++;

  std::string resolved;
  process_macros_r(mac, output, resolved, 0);
  output = std::move(resolved);

  mac->custom_macro_recursion_depth--;
}

static int grab_custom_macro_value_r(nagios_macros* mac,
                                     std::string_view macro_name,
                                     std::string_view arg1,
                                     std::string_view arg2,
                                     std::string& output) {
  family fam;
  std::string_view name;
  if (absl::StartsWith(macro_name, "_HOST")) {
    fam = family::host;
    name = macro_name.substr(5);
  } else if (absl::StartsWith(macro_name, "_SERVICE")) {
    fam = family::service;
    name = macro_name.substr(8);
  } else if (absl::StartsWith(macro_name, "_CONTACT")) {
    fam = family::contact;
    name = macro_name.substr(8);
  } else
    return ERROR;

  return resolve(
      mac, macro_name, fam, arg1, arg2, custom_policy,
      [mac, macro_name, name](const macro_target& t) -> std::string {
        const map_customvar& vars = t.hst   ? t.hst->custom_variables
                                    : t.svc ? t.svc->custom_variables
                                            : t.cntct->get_custom_variables();
        if (!name.empty())
          for (auto& [key, var] : vars)
            if (key == name) {
              std::string value = var.value();
              resolve_custom_macro_value(mac, value);
              return value;
            }
        if (t.hst)
          macros_logger->debug("macro {}: host '{}' has no variable '{}'",
                               macro_name, t.hst->name(), name);
        else if (t.svc)
          macros_logger->debug("macro {}: service '{}/{}' has no variable '{}'",
                               macro_name, t.svc->get_hostname(),
                               t.svc->description(), name);
        else
          macros_logger->debug("macro {}: contact '{}' has no variable '{}'",
                               macro_name, t.cntct->get_name(), name);
        return std::string();
      },
      output);
}

/**
 *  Get a notification macro.
 *
 *  @param[out] mac        Macro object.
 *  @param[in]  desc       Macro to get.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *  @param[out] free_macro Set to false.
 *
 *  @return OK on success.
 */
static int handle_notification_macro(nagios_macros* mac,
                                     const descriptor& desc,
                                     std::string const& arg1,
                                     std::string const& arg2,
                                     std::string& output,
                                     int* free_macro) {
  (void)arg1;
  (void)arg2;

  // Notification macros have already been pre-computed.
  output = desc.get(macro_target(), mac);
  *free_macro = false;

  return OK;
}

/**
 *  Get a date/time macro.
 *
 *  @param[out] mac        Macro object.
 *  @param[in]  desc       Macro to get.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *  @param[out] free_macro Set to true if output buffer must be freed by
 *                         caller.
 *
 *  @return OK on success.
 */
static int handle_datetime_macro(nagios_macros* mac,
                                 const descriptor& desc,
                                 std::string const& arg1,
                                 std::string const& arg2,
                                 std::string& output,
                                 int* free_macro) {
  macro_target target;
  target.when = time(nullptr);
  if (desc.id == MACRO_ISVALIDTIME || desc.id == MACRO_NEXTVALIDTIME) {
    // Find the timeperiod.
    auto it = timeperiod::timeperiods.find(arg1);
    if (it == timeperiod::timeperiods.end() || !it->second)
      return ERROR;
    target.tp = it->second.get();

    // What timestamp should we use?
    time_t test_time;
    if (!arg2.empty() && absl::SimpleAtoi(arg2, &test_time))
      target.when = test_time;
  }

  output = desc.get(target, mac);
  *free_macro = true;
  return OK;
}

/**
 *  Get a static macro.
 *
 *  @param[out] mac        Macro object.
 *  @param[in]  desc       Macro to get.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *  @param[out] free_macro Set to false.
 *
 *  @return OK on success.
 */
static int handle_static_macro(nagios_macros* mac,
                               const descriptor& desc,
                               std::string const& arg1,
                               std::string const& arg2,
                               std::string& output,
                               int* free_macro) {
  (void)mac;
  (void)arg1;
  (void)arg2;

  // No need to do any more work - these are already precomputed for us.
  output = desc.get(macro_target(), mac);
  *free_macro = false;
  return OK;
}

/**
 *  Get a summary macro.
 *
 *  @param[out] mac        Macro object.
 *  @param[in]  desc       Macro to get.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *  @param[out] free_macro Set to false.
 *
 *  @return OK on success.
 */
static int handle_summary_macro(nagios_macros* mac,
                                const descriptor& desc,
                                const std::string_view& arg1 [[maybe_unused]],
                                std::string const& arg2 [[maybe_unused]],
                                std::string& output,
                                int* free_macro) {
  output = desc.get(macro_target(), mac);

  // Tell caller to NOT free memory when done.
  *free_macro = false;

  return OK;
}

/**************************************
 *                                     *
 *          Global Functions           *
 *                                     *
 **************************************/

/**
 *  Compute all the summary macros ($TOTAL*$) and cache them in the macros,
 *  if not already done.
 *
 *  @param[in,out] mac The macros.
 */
void generate_summary_macros(nagios_macros* mac) {
  // Generate summary macros if needed.
  if (mac->x[MACRO_TOTALHOSTSUP].empty()) {
    // Get host totals.
    unsigned int host_problems(0);
    unsigned int host_problems_unhandled(0);
    unsigned int hosts_down(0);
    unsigned int hosts_down_unhandled(0);
    unsigned int hosts_unreachable(0);
    unsigned int hosts_unreachable_unhandled(0);
    unsigned int hosts_up(0);
    for (host_map::iterator it(com::centreon::engine::host::hosts.begin()),
         end(com::centreon::engine::host::hosts.end());
         it != end; ++it) {
      // Filter totals based on contact if necessary.
      bool authorized(mac->contact_ptr ? is_contact_for_notifier(
                                             it->second.get(), mac->contact_ptr)
                                       : true);
      if (authorized) {
        bool problem(true);
        if ((it->second->get_current_state() == host::state_up) &&
            it->second->has_been_checked())
          hosts_up++;
        else if (it->second->get_current_state() == host::state_down) {
          if (it->second->get_scheduled_downtime_depth() > 0)
            problem = false;
          if (it->second->problem_has_been_acknowledged())
            problem = false;
          if (!it->second->active_checks_enabled())
            problem = false;
          if (problem)
            hosts_down_unhandled++;
          hosts_down++;
        } else if (it->second->get_current_state() == host::state_unreachable) {
          if (it->second->get_scheduled_downtime_depth() > 0)
            problem = false;
          if (it->second->problem_has_been_acknowledged())
            problem = false;
          if (!it->second->active_checks_enabled())
            problem = false;
          if (problem)
            hosts_unreachable_unhandled++;
          hosts_unreachable++;
        }
      }
    }
    host_problems = hosts_down + hosts_unreachable;
    host_problems_unhandled =
        hosts_down_unhandled + hosts_unreachable_unhandled;

    // Get service totals.
    unsigned int service_problems(0);
    unsigned int service_problems_unhandled(0);
    unsigned int services_critical(0);
    unsigned int services_critical_unhandled(0);
    unsigned int services_ok(0);
    unsigned int services_unknown(0);
    unsigned int services_unknown_unhandled(0);
    unsigned int services_warning(0);
    unsigned int services_warning_unhandled(0);

    for (service_map::iterator it(service::services.begin()),
         end(service::services.end());
         it != end; ++it) {
      // Filter totals based on contact if necessary.
      bool authorized(mac->contact_ptr ? is_contact_for_notifier(
                                             it->second.get(), mac->contact_ptr)
                                       : true);
      if (authorized) {
        bool problem(true);
        if (it->second->get_current_state() == service::state_ok &&
            it->second->has_been_checked())
          services_ok++;
        else if (it->second->get_current_state() == service::state_warning) {
          host* temp_host{nullptr};
          host_map::const_iterator found(
              host::hosts.find(it->second->get_hostname()));
          if (found != host::hosts.end())
            temp_host = found->second.get();

          if (temp_host != nullptr &&
              (temp_host->get_current_state() == host::state_down ||
               temp_host->get_current_state() == host::state_unreachable))
            problem = false;
          if (it->second->get_scheduled_downtime_depth() > 0)
            problem = false;
          if (it->second->problem_has_been_acknowledged())
            problem = false;
          if (!it->second->active_checks_enabled())
            problem = false;
          if (problem)
            services_warning_unhandled++;
          services_warning++;
        } else if (it->second->get_current_state() == service::state_unknown) {
          host* temp_host{nullptr};
          host_map::const_iterator found(
              host::hosts.find(it->second->get_hostname()));
          if (found != host::hosts.end())
            temp_host = found->second.get();

          if (temp_host != nullptr &&
              (temp_host->get_current_state() == host::state_down ||
               temp_host->get_current_state() == host::state_unreachable))
            problem = false;
          if (it->second->get_scheduled_downtime_depth() > 0)
            problem = false;
          if (it->second->problem_has_been_acknowledged())
            problem = false;
          if (!it->second->active_checks_enabled())
            problem = false;
          if (problem)
            services_unknown_unhandled++;
          services_unknown++;
        } else if (it->second->get_current_state() == service::state_critical) {
          host* temp_host{nullptr};
          host_map::const_iterator found(
              host::hosts.find(it->second->get_hostname()));
          if (found != host::hosts.end())
            temp_host = found->second.get();

          if (temp_host != nullptr &&
              (temp_host->get_current_state() == host::state_down ||
               temp_host->get_current_state() == host::state_unreachable))
            problem = false;
          if (it->second->get_scheduled_downtime_depth() > 0)
            problem = false;
          if (it->second->problem_has_been_acknowledged())
            problem = false;
          if (!it->second->active_checks_enabled())
            problem = false;
          if (problem)
            services_critical_unhandled++;
          services_critical++;
        }
      }
    }
    service_problems = services_warning + services_critical + services_unknown;
    service_problems_unhandled = services_warning_unhandled +
                                 services_critical_unhandled +
                                 services_unknown_unhandled;

    // These macros are time-intensive to compute, and will likely be
    // r, so save them all for future use.
    mac->x[MACRO_TOTALHOSTSUP] = fmt::to_string(hosts_up);
    mac->x[MACRO_TOTALHOSTSDOWN] = fmt::to_string(hosts_down);
    mac->x[MACRO_TOTALHOSTSUNREACHABLE] = fmt::to_string(hosts_unreachable);
    mac->x[MACRO_TOTALHOSTSDOWNUNHANDLED] =
        fmt::to_string(hosts_down_unhandled);
    mac->x[MACRO_TOTALHOSTSUNREACHABLEUNHANDLED] =
        fmt::to_string(hosts_unreachable_unhandled);
    mac->x[MACRO_TOTALHOSTPROBLEMS] = fmt::to_string(host_problems);
    mac->x[MACRO_TOTALHOSTPROBLEMSUNHANDLED] =
        fmt::to_string(host_problems_unhandled);
    mac->x[MACRO_TOTALSERVICESOK] = fmt::to_string(services_ok);
    mac->x[MACRO_TOTALSERVICESWARNING] = fmt::to_string(services_warning);
    mac->x[MACRO_TOTALSERVICESCRITICAL] = fmt::to_string(services_critical);
    mac->x[MACRO_TOTALSERVICESUNKNOWN] = fmt::to_string(services_unknown);
    mac->x[MACRO_TOTALSERVICESWARNINGUNHANDLED] =
        fmt::to_string(services_warning_unhandled);
    mac->x[MACRO_TOTALSERVICESCRITICALUNHANDLED] =
        fmt::to_string(services_critical_unhandled);
    mac->x[MACRO_TOTALSERVICESUNKNOWNUNHANDLED] =
        fmt::to_string(services_unknown_unhandled);
    mac->x[MACRO_TOTALSERVICEPROBLEMS] = fmt::to_string(service_problems);
    mac->x[MACRO_TOTALSERVICEPROBLEMSUNHANDLED] =
        fmt::to_string(service_problems_unhandled);
  }
}

/* this is the big one */
int grab_macro_value_r(nagios_macros* mac,
                       const std::string_view& macro_name,
                       std::string& output,
                       int* clean_options,
                       int* free_macro) {
  std::string_view buf;
  std::string_view arg[2];

  unsigned int x;
  int result = OK;

  if (macro_name.empty() || clean_options == nullptr || free_macro == nullptr)
    return ERROR;

  /* split the name and its arguments (host name, hostgroup name, service
   * description or delimiter) */
  auto arr = absl::StrSplit(macro_name, ':');
  auto it = arr.begin();

  // The base name
  if (it != arr.end()) {
    buf = *it;
    ++it;
  }

  // First argument
  if (it != arr.end()) {
    arg[0] = *it;
    ++it;
  }
  // Second argument
  if (it != arr.end()) {
    arg[1] = *it;
  }

  /* BY DEFAULT, TELL CALLER TO FREE MACRO BUFFER WHEN DONE */
  *free_macro = true;

  /***** X MACROS *****/
  const descriptor* desc = find_descriptor(buf);
  if (desc) {
    macros_logger->trace("  macros[{}] ({}) match.", desc->id, desc->name);

    /* get the macro value */
    result = grab_macrox_value_r(mac, *desc, std::string(arg[0]),
                                 std::string(arg[1]), output, free_macro);

    /* post-processing */
    if (desc->cleaned) {
      *clean_options |= (STRIP_ILLEGAL_MACRO_CHARS | ESCAPE_MACRO_CHARS);
      macros_logger->trace("  New clean options: {}", *clean_options);
    }
  }
  /***** ARGV MACROS *****/
  else if (macro_name.size() > 3 && strncmp(macro_name.data(), "ARG", 3) == 0) {
    /* which arg do we want? */
    if (!absl::SimpleAtoi(macro_name.substr(3), &x)) {
      macros_logger->error(
          "Error: could not grab macro value : '{}' must be a positive integer",
          macro_name.substr(3));
      return ERROR;
    }

    if (!x || x > MAX_COMMAND_ARGUMENTS) {
      return ERROR;
    }

    /* use a pre-computed macro value */
    output = mac->argv[x - 1];
    *free_macro = false;
  }
  /***** USER MACROS *****/
  else if (macro_name.size() > 4 &&
           strncmp(macro_name.data(), "USER", 4) == 0) {
    /* which macro do we want? */
    if (!absl::SimpleAtoi(macro_name.substr(4), &x)) {
      macros_logger->error(
          "Error: could not grab macro value : '{}' must be a positive integer",
          macro_name.substr(4));
      return ERROR;
    }

    if (!x || x > MAX_USER_MACROS) {
      return ERROR;
    }

    /* use a pre-computed macro value */
    output = macro_user[x - 1];
    *free_macro = false;
  }

  /***** CONTACT ADDRESS MACROS *****/
  else if (buf.size() > 14 && buf.compare(0, 14, "CONTACTADDRESS") == 0) {
    /* which address do we want? (buf, the name without the arguments of an
     * on-demand macro) */
    if (!absl::SimpleAtoi(buf.substr(14), &x)) {
      macros_logger->error(
          "Error: could not grab macro value : '{}' must be a positive integer",
          buf.substr(14));
      return ERROR;
    }
    x -= 1;

    result = resolve(
        mac, buf, family::contact, arg[0], arg[1], contact_address_policy,
        [x, buf](const macro_target& t) -> std::string {
          if (x >= MAX_CONTACT_ADDRESSES) {
            macros_logger->debug(
                "macro {}: the address number must be between 1 and {}", buf,
                MAX_CONTACT_ADDRESSES);
            return std::string();
          }
          /* the contact may have less than MAX_CONTACT_ADDRESSES addresses */
          if (x < t.cntct->get_addresses().size())
            return t.cntct->get_address(x);
          return std::string();
        },
        output);
  }
  /***** CUSTOM VARIABLE MACROS *****/
  else if (macro_name[0] == '_') {
    /* get the macro value */

    result = grab_custom_macro_value_r(mac, buf, arg[0], arg[1], output);
  } else {
    auto it =
        configuration::applier::state::instance().user_macros_find(macro_name);
    if (it != configuration::applier::state::instance().user_macros().end()) {
      output = it->second;
      result = OK;
    }
    /* no macro matched... */
    else {
      macros_logger->trace(" WARNING: Could not find a macro matching '{}'!",
                           macro_name);
      result = ERROR;
    }
  }

  // some macros are encrypted?
  if (credentials_decrypt) {
    if (!output.compare(0, 5, "raw::")) {
      output.erase(0, 5);
    } else if (!output.compare(0, 9, "encrypt::")) {
      try {
        output =
            credentials_decrypt->decrypt(std::string_view(output).substr(9));
      } catch (const std::exception& e) {
        SPDLOG_LOGGER_ERROR(macros_logger,
                            "fail to decrypt content of macro {}: {}",
                            macro_name, e.what());
      }
    }
  }
  return result;
}

/**
 *  Grab a macro value.
 *
 *  @param[out] mac        Macro object.
 *  @param[in]  desc       Macro to get.
 *  @param[in]  arg1       Argument 1.
 *  @param[in]  arg2       Argument 2.
 *  @param[out] output     Output buffer.
 *  @param[out] free_macro Set to true if output buffer must be freed by
 *                         caller.
 *
 *  @return OK on success.
 */
int grab_macrox_value_r(nagios_macros* mac,
                        const descriptor& desc,
                        std::string const& arg1,
                        std::string const& arg2,
                        std::string& output,
                        int* free_macro) {
  if (!mac || !free_macro)
    return ERROR;

  switch (desc.fam) {
    case family::host:
    case family::hostgroup:
    case family::service:
    case family::servicegroup:
    case family::contact:
    case family::contactgroup:
      *free_macro = true;
      return resolve(
          mac, desc.name, desc.fam, arg1, arg2, standard_policy,
          [&desc, mac](const macro_target& t) { return desc.get(t, mac); },
          output);
    case family::notification:
      return handle_notification_macro(mac, desc, arg1, arg2, output,
                                       free_macro);
    case family::datetime:
      return handle_datetime_macro(mac, desc, arg1, arg2, output, free_macro);
    case family::statics:
      return handle_static_macro(mac, desc, arg1, arg2, output, free_macro);
    case family::summary:
      return handle_summary_macro(mac, desc, arg1, arg2, output, free_macro);
  }
  return ERROR;
}
