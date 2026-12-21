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

#ifndef CCE_MACROS_MACRO_CONTEXT_HH
#define CCE_MACROS_MACRO_CONTEXT_HH

#include <absl/container/flat_hash_set.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "com/centreon/engine/notifier.hh"
#include "engine/macros/defines.hh"

namespace com::centreon::engine {

class contact;
class contactgroup;
class host;
class hostgroup;
class notifier;
class service;
class servicegroup;

/**
 * @brief The values of the $NOTIFICATION*$ macros, given by the notification
 * being sent.
 */
struct notification_values {
  com::centreon::engine::notifier::reason_type type;
  uint32_t number;
  bool is_escalated;
  std::string recipients;
  std::string author;
  std::string author_name;
  std::string author_alias;
  std::string comment;
};

/**
 * @brief The context in which the macros are expanded: the objects they are
 * about, the notification being sent and the arguments of the command.
 */
class macro_context {
 public:
  void set_host(host* hst);
  void set_service(service* svc);
  void set_contact(contact* cntct);
  void set_arguments(std::string_view spec, int options);
  void clear_argv();
  void reset();

  std::array<std::string, MAX_COMMAND_ARGUMENTS> argv;
  /* Macros copied as is: another program (the agent) resolves them. */
  absl::flat_hash_set<std::string_view> kept_macros;
  host* host_ptr = nullptr;
  hostgroup* hostgroup_ptr = nullptr;
  service* service_ptr = nullptr;
  servicegroup* servicegroup_ptr = nullptr;
  contact* contact_ptr = nullptr;
  contactgroup* contactgroup_ptr = nullptr;

  /* Only set while a notification is sent. */
  std::optional<notification_values> notification;

  /* Cache of the $TOTAL*$ macros, they depend on contact_ptr. */
  std::optional<std::array<uint32_t, MACRO_SUMMARY_COUNT>> summary;
  /* Cache of the $TOTALHOSTSERVICES*$ macros of host_ptr. */
  std::optional<std::array<uint32_t, MACRO_HOST_SERVICES_COUNT>> host_services;

  /* How many custom macro values are being expanded one in another (see
   * MAX_CUSTOM_MACRO_RECURSION_DEPTH). Above 0, a $X$ that cannot be resolved
   * is kept as is: the value of a custom macro may hold a '$' for itself. */
  int custom_macro_depth = 0;

  /* How many notes or URLs (notes, notes_url, action_url of the hosts, the
   * services and their groups) are being expanded one in another (see
   * MAX_NOTES_MACRO_RECURSION_DEPTH). */
  int notes_macro_depth = 0;
};

/**
 *  Counts one more value being expanded in another, for the time of a scope.
 */
class depth_guard {
  int& _depth;

 public:
  explicit depth_guard(int& depth) : _depth(depth) { ++_depth; }
  ~depth_guard() noexcept { --_depth; }
  depth_guard(const depth_guard&) = delete;
  depth_guard& operator=(const depth_guard&) = delete;
};

}  // namespace com::centreon::engine

#endif  // !CCE_MACROS_MACRO_CONTEXT_HH
