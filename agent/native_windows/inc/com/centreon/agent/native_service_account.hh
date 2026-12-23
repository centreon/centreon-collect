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

#ifndef CENTREON_AGENT_NATIVE_SERVICE_ACCOUNT_HH
#define CENTREON_AGENT_NATIVE_SERVICE_ACCOUNT_HH

#include <windows.h>

#include <aclapi.h>
#include <authz.h>

#include "service_account.hh"

namespace com::centreon::agent {

/**
 * @brief Rights of a Windows account computed by AuthzAccessCheck from the
 * security descriptor of files and registry keys, with the groups of the
 * account. Privileges are not taken into account.
 */
class native_service_account : public service_account {
  std::string _name;
  std::vector<BYTE> _sid;
  AUTHZ_RESOURCE_MANAGER_HANDLE _resource_manager = nullptr;
  AUTHZ_CLIENT_CONTEXT_HANDLE _context = nullptr;
  std::string _context_error;

  bool _check(const std::string& object,
              SE_OBJECT_TYPE type,
              ACCESS_MASK desired,
              std::string_view what,
              std::string& error) const;

 protected:
  bool _can_modify(const std::filesystem::path& path,
                   std::string& error) const override;
  bool _can_create_in(const std::filesystem::path& dir,
                      bool create_directories,
                      std::string& error) const override;

 public:
  native_service_account(std::string name, std::vector<BYTE> sid);
  ~native_service_account() override;

  native_service_account(const native_service_account&) = delete;
  native_service_account& operator=(const native_service_account&) = delete;

  const std::string& name() const override { return _name; }
  std::string_view limits() const override;

  bool can_read(const std::filesystem::path& path,
                std::string& error) const override;
  bool can_execute(const std::filesystem::path& path,
                   std::string& error) const override;
  bool can_update_config_reference(const std::string& config_reference,
                                   std::string& error) const override;
};

}  // namespace com::centreon::agent

#endif
