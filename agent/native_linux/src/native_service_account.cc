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

#include <grp.h>
#include <unistd.h>

#include "native_service_account.hh"

using namespace com::centreon::agent;

namespace {
// User= of the systemd unit (scripts/centagent.service)
constexpr const char* service_user = "centreon-monitoring-agent";
}  // namespace

native_service_account::native_service_account(std::string name,
                                               uid_t uid,
                                               std::vector<gid_t> gids)
    : _name(std::move(name)), _uid(uid), _gids(std::move(gids)) {}

/**
 * @brief account of a user, with its primary and supplementary groups
 */
std::shared_ptr<native_service_account> native_service_account::load(
    const struct passwd& pw) {
  int nb_groups = 32;
  std::vector<gid_t> gids(nb_groups);
  if (getgrouplist(pw.pw_name, pw.pw_gid, gids.data(), &nb_groups) < 0) {
    gids.resize(nb_groups);
    getgrouplist(pw.pw_name, pw.pw_gid, gids.data(), &nb_groups);
  }
  gids.resize(nb_groups);
  return std::make_shared<native_service_account>(pw.pw_name, pw.pw_uid,
                                                  std::move(gids));
}

/**
 * @brief the account has `access` on the object whose status is `st`
 */
bool native_service_account::_allowed(const struct stat& st, int access) const {
  if (_uid == 0) {
    // root ignores read and write bits, runs a file with an execute bit
    return !(access & e_execute) || S_ISDIR(st.st_mode) ||
           (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH));
  }
  int bits;
  if (st.st_uid == _uid) {
    bits = (st.st_mode >> 6) & 7;
  } else if (std::find(_gids.begin(), _gids.end(), st.st_gid) != _gids.end()) {
    bits = (st.st_mode >> 3) & 7;
  } else {
    bits = st.st_mode & 7;
  }
  return (bits & access) == access;
}

std::string native_service_account::_describe(const std::filesystem::path& path,
                                              const struct stat& st) {
  struct passwd* pw = getpwuid(st.st_uid);
  struct group* gr = getgrgid(st.st_gid);
  return fmt::format("{} (owner {}, group {}, mode {:04o})", path.string(),
                     // to_string temporaries live until the end of format
                     pw ? std::string_view(pw->pw_name)
                        : std::string_view(std::to_string(st.st_uid)),
                     gr ? std::string_view(gr->gr_name)
                        : std::string_view(std::to_string(st.st_gid)),
                     st.st_mode & 07777);
}

/**
 * @brief the account has `access` on `path` and can search every directory
 * above it
 */
bool native_service_account::_check(const std::filesystem::path& path,
                                    int access,
                                    std::string_view what,
                                    std::string& error) const {
  std::error_code ec;
  const std::filesystem::path abs =
      std::filesystem::absolute(path, ec).lexically_normal();
  struct stat st;
  for (std::filesystem::path dir = abs.parent_path();;
       dir = dir.parent_path()) {
    if (::stat(dir.c_str(), &st) != 0) {
      error = fmt::format("can't read the permissions of {}: {}", dir.string(),
                          std::strerror(errno));
      return false;
    }
    if (!_allowed(st, e_execute)) {
      error = fmt::format("{} can't enter the directory {}", _name,
                          _describe(dir, st));
      return false;
    }
    if (dir == dir.parent_path()) {
      break;
    }
  }
  if (::stat(abs.c_str(), &st) != 0) {
    error = fmt::format("{}: {}", abs.string(), std::strerror(errno));
    return false;
  }
  if (!_allowed(st, access)) {
    error = fmt::format("{} can't {} {}", _name, what, _describe(abs, st));
    return false;
  }
  return true;
}

bool native_service_account::_can_modify(const std::filesystem::path& path,
                                         std::string& error) const {
  return _check(path, e_write, "write", error);
}

bool native_service_account::_can_create_in(const std::filesystem::path& dir,
                                            bool create_directories,
                                            std::string& error) const {
  return _check(
      dir, e_write | e_execute,
      create_directories ? "create directories in" : "create files in", error);
}

std::string_view native_service_account::limits() const {
  return "owner, group and mode bits; ACLs and SELinux are not taken into "
         "account";
}

bool native_service_account::can_read(const std::filesystem::path& path,
                                      std::string& error) const {
  return _check(path, e_read, "read", error);
}

bool native_service_account::can_execute(const std::filesystem::path& path,
                                         std::string& error) const {
  return _check(path, e_execute, "run", error);
}

/**
 * @brief the CA bootstrap rewrites the JSON configuration file in place
 */
bool native_service_account::can_update_config_reference(
    const std::string& config_reference,
    std::string& error) const {
  return _check(config_reference, e_write, "write", error);
}

/**
 * @brief On Linux the agent service runs as the user of the systemd unit.
 */
service_account::pointer service_account::load_service(const std::string&,
                                                       std::string& error) {
  struct passwd* pw = getpwnam(service_user);
  if (!pw) {
    error = fmt::format("the account {} of the agent service doesn't exist",
                        service_user);
    return nullptr;
  }
  return native_service_account::load(*pw);
}

service_account::pointer service_account::current_user() {
  struct passwd* pw = getpwuid(geteuid());
  if (!pw) {
    return std::make_shared<native_service_account>(
        std::to_string(geteuid()), geteuid(), std::vector<gid_t>{getegid()});
  }
  return native_service_account::load(*pw);
}
