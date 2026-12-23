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

#ifndef CENTREON_AGENT_SERVICE_ACCOUNT_HH
#define CENTREON_AGENT_SERVICE_ACCOUNT_HH

namespace com::centreon::agent {

/**
 * @brief Rights of the account that runs the agent service. The diagnostic is
 * run by another account (root, an administrator): the rights are computed
 * from the permissions of the files for the service account, files are never
 * opened to find out.
 *
 * Derived by native_service_account (native_linux, native_windows), which
 * also implements load_service and current_user.
 */
class service_account {
 protected:
  /**
   * @brief the account can write to the existing file `path`
   */
  virtual bool _can_modify(const std::filesystem::path& path,
                           std::string& error) const = 0;
  /**
   * @brief the account can create a file, and its missing directories when
   * `create_directories` is true, in the existing directory `dir`
   */
  virtual bool _can_create_in(const std::filesystem::path& dir,
                              bool create_directories,
                              std::string& error) const = 0;

 public:
  using pointer = std::shared_ptr<service_account>;

  virtual ~service_account() = default;

  /**
   * @brief name of the account, shown in the report
   */
  virtual const std::string& name() const = 0;
  /**
   * @brief what the computation does not take into account
   */
  virtual std::string_view limits() const = 0;

  /**
   * @param error filled with the reason when the answer is false
   */
  virtual bool can_read(const std::filesystem::path& path,
                        std::string& error) const = 0;
  virtual bool can_execute(const std::filesystem::path& path,
                           std::string& error) const = 0;
  /**
   * @brief the account can write `path`: the file if it exists, otherwise
   * create it, and its missing directories, in its nearest existing parent
   */
  bool can_write(const std::filesystem::path& path, std::string& error) const;
  /**
   * @brief the account can write the values of the registry key
   * HKEY_LOCAL_MACHINE\`key`, as the CA bootstrap does on Windows. Always
   * false on Linux, which has no registry.
   */
  virtual bool can_write_registry_key(const std::string& key,
                                      std::string& error) const;

  /**
   * @brief account of the agent service `service_name` (Windows), or of the
   * systemd unit of the agent (Linux, the name is not used)
   *
   * @return nullptr, with `error` filled, when it can't be found
   */
  static pointer load_service(const std::string& service_name,
                              std::string& error);
  /**
   * @brief account running this process (tests, service account not found)
   */
  static pointer current_user();
};

}  // namespace com::centreon::agent

#endif
