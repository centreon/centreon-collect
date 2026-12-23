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

#include "service_account.hh"

namespace com::centreon::agent {

/**
 * @brief The account can write `path`: the file if it exists, otherwise
 * create it, and its missing directories (created by the agent), in its
 * nearest existing parent.
 */
bool service_account::can_write(const std::filesystem::path& path,
                                std::string& error) const {
  std::error_code ec;
  const std::filesystem::path file =
      std::filesystem::absolute(path, ec).lexically_normal();
  if (std::filesystem::exists(file, ec)) {
    if (std::filesystem::is_directory(file, ec)) {
      error = fmt::format("{} is a directory", file.string());
      return false;
    }
    return _can_modify(file, error);
  }
  std::filesystem::path dir = file.parent_path();
  while (!std::filesystem::exists(dir, ec) && dir != dir.parent_path()) {
    dir = dir.parent_path();
  }
  if (!std::filesystem::is_directory(dir, ec)) {
    error = fmt::format("{} is not a directory", dir.string());
    return false;
  }
  return _can_create_in(dir, dir != file.parent_path(), error);
}

bool service_account::can_write_registry_key(const std::string& key,
                                             std::string& error) const {
  error =
      fmt::format("{} is a registry key, and only Windows has a registry", key);
  return false;
}

}  // namespace com::centreon::agent
