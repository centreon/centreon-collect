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
#include "com/centreon/engine/bam_virtual_host.hh"

#include <absl/strings/match.h>
#include <absl/strings/numbers.h>
#include <fmt/format.h>
#include <functional>

namespace com::centreon::engine::bam_virtual_host {

namespace {
constexpr std::string_view prefix{"_Module_BAM_"};
std::string _poller_id_bam_name;
std::string _uid_bam_name;
}  // namespace

/**
 * @brief Set the two ids the BAM virtual host '_Module_BAM_<id>' may be
 * named after. They come from the Broker configuration and do not change on
 * reload.
 *
 * @param original_poller_id The 'poller_id' key of the Broker configuration.
 * @param uid The Broker uid.
 */
void set_poller_ids(uint64_t original_poller_id, uint64_t uid) {
  if (original_poller_id != uid && uid && original_poller_id) {
    _poller_id_bam_name = fmt::format("_Module_BAM_{}", original_poller_id);
    _uid_bam_name = fmt::format("_Module_BAM_{}", uid);
  } else {
    _poller_id_bam_name.clear();
    _uid_bam_name.clear();
  }
}

/**
 * @brief The Broker 'uid' key overrides 'poller_id', so BAM may name the
 * virtual host with one id while the Engine configuration uses the other.
 *
 * @param host_name A host name.
 *
 * @return The BAM virtual host name built with the other id, or std::nullopt
 * if host_name is not '_Module_BAM_<id>' with one of the two ids, or if both
 * ids are equal.
 */
std::optional<std::reference_wrapper<const std::string>> other_name(
    std::string_view host_name) {
  if (_uid_bam_name.empty())
    return std::nullopt;

  if (host_name == _poller_id_bam_name) {
    return std::cref(_uid_bam_name);
  } else if (host_name == _uid_bam_name) {
    return std::cref(_poller_id_bam_name);
  }
  return std::nullopt;
}

}  // namespace com::centreon::engine::bam_virtual_host
