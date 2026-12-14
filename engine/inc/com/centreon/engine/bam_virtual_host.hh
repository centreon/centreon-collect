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
#ifndef CCE_BAM_VIRTUAL_HOST_HH
#define CCE_BAM_VIRTUAL_HOST_HH

namespace com::centreon::engine::bam_virtual_host {

void set_poller_ids(uint64_t original_poller_id, uint64_t uid);
std::optional<std::reference_wrapper<const std::string>> other_name(
    std::string_view host_name);

}  // namespace com::centreon::engine::bam_virtual_host

#endif /* !CCE_BAM_VIRTUAL_HOST_HH */
