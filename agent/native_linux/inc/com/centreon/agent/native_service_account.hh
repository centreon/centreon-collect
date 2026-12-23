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

#include <pwd.h>
#include <sys/stat.h>

#include "service_account.hh"

namespace com::centreon::agent {

/**
 * @brief Rights of a Linux account computed from the owner, the group and the
 * mode bits of files and of the directories above them. ACLs and SELinux are
 * not taken into account.
 */
class native_service_account : public service_account {
  enum e_access { e_execute = 1, e_write = 2, e_read = 4 };

  std::string _name;
  uid_t _uid;
  std::vector<gid_t> _gids;

  bool _allowed(const struct stat& st, int access) const;
  static std::string _describe(const std::filesystem::path& path,
                               const struct stat& st);
  bool _check(const std::filesystem::path& path,
              int access,
              std::string_view what,
              std::string& error) const;

 protected:
  bool _can_modify(const std::filesystem::path& path,
                   std::string& error) const override;
  bool _can_create_in(const std::filesystem::path& dir,
                      bool create_directories,
                      std::string& error) const override;

 public:
  native_service_account(std::string name, uid_t uid, std::vector<gid_t> gids);

  static std::shared_ptr<native_service_account> load(const struct passwd& pw);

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
