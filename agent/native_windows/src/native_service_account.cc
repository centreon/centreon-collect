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

#include "native_service_account.hh"

#pragma comment(lib, "authz.lib")

using namespace com::centreon::agent;

namespace {
// default account of a service created by the installer
constexpr const char* local_system = "LocalSystem";

/**
 * @brief SID of an account name as given by the service configuration
 * (LocalSystem, NT AUTHORITY\LocalService, .\user, DOMAIN\user)
 */
std::vector<BYTE> account_sid(std::string name, std::string& error) {
  if (_stricmp(name.c_str(), local_system) == 0) {
    std::vector<BYTE> sid(SECURITY_MAX_SID_SIZE);
    DWORD size = static_cast<DWORD>(sid.size());
    if (!::CreateWellKnownSid(WinLocalSystemSid, nullptr, sid.data(), &size)) {
      error = fmt::format("can't build the SID of {}: {}", name,
                          std::system_category().message(::GetLastError()));
      return {};
    }
    sid.resize(size);
    return sid;
  }
  if (name.rfind(".\\", 0) == 0) {
    name = name.substr(2);
  }
  DWORD sid_size = 0;
  DWORD domain_size = 0;
  SID_NAME_USE use;
  ::LookupAccountNameA(nullptr, name.c_str(), nullptr, &sid_size, nullptr,
                       &domain_size, &use);
  std::vector<BYTE> sid(sid_size);
  std::string domain(domain_size, '\0');
  if (!sid_size ||
      !::LookupAccountNameA(nullptr, name.c_str(), sid.data(), &sid_size,
                            domain.data(), &domain_size, &use)) {
    error = fmt::format("can't find the account {}: {}", name,
                        std::system_category().message(::GetLastError()));
    return {};
  }
  return sid;
}

/**
 * @brief account that runs the service `service_name`, empty when the service
 * isn't installed
 */
std::string service_start_name(const std::string& service_name,
                               std::string& error) {
  SC_HANDLE manager = ::OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager) {
    error = fmt::format("can't open the service manager: {}",
                        std::system_category().message(::GetLastError()));
    return {};
  }
  SC_HANDLE service =
      ::OpenServiceA(manager, service_name.c_str(), SERVICE_QUERY_CONFIG);
  if (!service) {
    error = fmt::format("the service {} is not installed: {}", service_name,
                        std::system_category().message(::GetLastError()));
    ::CloseServiceHandle(manager);
    return {};
  }
  DWORD needed = 0;
  ::QueryServiceConfigA(service, nullptr, 0, &needed);
  std::vector<BYTE> buffer(needed);
  std::string name;
  auto* service_config =
      reinterpret_cast<QUERY_SERVICE_CONFIGA*>(buffer.data());
  if (needed &&
      ::QueryServiceConfigA(service, service_config, needed, &needed)) {
    name = service_config->lpServiceStartName
               ? service_config->lpServiceStartName
               : local_system;
  } else {
    error = fmt::format("can't read the configuration of the service {}: {}",
                        service_name,
                        std::system_category().message(::GetLastError()));
  }
  ::CloseServiceHandle(service);
  ::CloseServiceHandle(manager);
  return name;
}

}  // namespace

native_service_account::native_service_account(std::string name,
                                               std::vector<BYTE> sid)
    : _name(std::move(name)), _sid(std::move(sid)) {
  if (_sid.empty()) {
    _context_error = fmt::format("the SID of {} is unknown", _name);
    return;
  }
  LUID identifier{};
  if (!::AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, nullptr,
                                        nullptr, nullptr, nullptr,
                                        &_resource_manager)) {
    _context_error =
        fmt::format("can't initialize the rights computation: {}",
                    std::system_category().message(::GetLastError()));
    return;
  }
  if (!::AuthzInitializeContextFromSid(0, _sid.data(), _resource_manager,
                                       nullptr, identifier, nullptr,
                                       &_context)) {
    _context_error =
        fmt::format("can't compute the groups of {}: {}", _name,
                    std::system_category().message(::GetLastError()));
    _context = nullptr;
  }
}

native_service_account::~native_service_account() {
  if (_context) {
    ::AuthzFreeContext(_context);
  }
  if (_resource_manager) {
    ::AuthzFreeResourceManager(_resource_manager);
  }
}

/**
 * @brief the account is granted `desired` on `object`
 */
bool native_service_account::_check(const std::string& object,
                                    SE_OBJECT_TYPE type,
                                    ACCESS_MASK desired,
                                    std::string_view what,
                                    std::string& error) const {
  if (!_context) {
    error = _context_error;
    return false;
  }
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  DWORD status = ::GetNamedSecurityInfoA(
      object.c_str(), type,
      OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
          DACL_SECURITY_INFORMATION,
      nullptr, nullptr, nullptr, nullptr, &descriptor);
  if (status != ERROR_SUCCESS) {
    error = fmt::format("can't read the permissions of {}: {}", object,
                        std::system_category().message(status));
    return false;
  }

  AUTHZ_ACCESS_REQUEST request{};
  request.DesiredAccess = MAXIMUM_ALLOWED;
  ACCESS_MASK granted = 0;
  DWORD access_error = 0;
  AUTHZ_ACCESS_REPLY reply{};
  reply.ResultListLength = 1;
  reply.GrantedAccessMask = &granted;
  reply.Error = &access_error;
  BOOL checked = ::AuthzAccessCheck(0, _context, &request, nullptr, descriptor,
                                    nullptr, 0, &reply, nullptr);
  DWORD check_error = checked ? 0 : ::GetLastError();
  ::LocalFree(descriptor);
  if (!checked) {
    error = fmt::format("can't compute the rights on {}: {}", object,
                        std::system_category().message(check_error));
    return false;
  }
  if ((granted & desired) != desired) {
    error = fmt::format("{} can't {} {}", _name, what, object);
    return false;
  }
  return true;
}

bool native_service_account::_can_modify(const std::filesystem::path& path,
                                         std::string& error) const {
  return _check(path.string(), SE_FILE_OBJECT, FILE_WRITE_DATA, "write", error);
}

bool native_service_account::_can_create_in(const std::filesystem::path& dir,
                                            bool create_directories,
                                            std::string& error) const {
  return _check(
      dir.string(), SE_FILE_OBJECT,
      create_directories ? FILE_ADD_SUBDIRECTORY : FILE_ADD_FILE,
      create_directories ? "create directories in" : "create files in", error);
}

std::string_view native_service_account::limits() const {
  return "access control lists and groups of the account; privileges are not "
         "taken into account";
}

bool native_service_account::can_read(const std::filesystem::path& path,
                                      std::string& error) const {
  return _check(path.string(), SE_FILE_OBJECT, FILE_GENERIC_READ, "read",
                error);
}

bool native_service_account::can_execute(const std::filesystem::path& path,
                                         std::string& error) const {
  return _check(path.string(), SE_FILE_OBJECT, FILE_GENERIC_EXECUTE, "run",
                error);
}

/**
 * @brief the CA bootstrap writes the ca_certificate value of the registry key
 * of the agent
 */
bool native_service_account::can_update_config_reference(
    const std::string& config_reference,
    std::string& error) const {
  return _check("MACHINE\\" + config_reference, SE_REGISTRY_KEY, KEY_SET_VALUE,
                "write the registry key", error);
}

/**
 * @brief On Windows the service is named after the last part of its registry
 * key (SOFTWARE\Centreon\<service name>) and runs as the account of its
 * configuration (LocalSystem by default).
 */
service_account::pointer service_account::load_service(
    const std::string& config_reference,
    std::string& error) {
  const std::string service_name =
      config_reference.substr(config_reference.rfind('\\') + 1);
  std::string name = service_start_name(service_name, error);
  if (name.empty()) {
    return nullptr;
  }
  std::vector<BYTE> sid = account_sid(name, error);
  if (sid.empty()) {
    return nullptr;
  }
  return std::make_shared<native_service_account>(name, std::move(sid));
}

service_account::pointer service_account::current_user() {
  std::vector<BYTE> sid;
  std::string name = "current user";
  HANDLE token = nullptr;
  if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    if (size &&
        ::GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
      PSID user_sid = reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
      DWORD sid_length = ::GetLengthSid(user_sid);
      sid.assign(static_cast<BYTE*>(user_sid),
                 static_cast<BYTE*>(user_sid) + sid_length);
      char user[256];
      char domain[256];
      DWORD user_size = sizeof(user);
      DWORD domain_size = sizeof(domain);
      SID_NAME_USE use;
      if (::LookupAccountSidA(nullptr, user_sid, user, &user_size, domain,
                              &domain_size, &use)) {
        name = fmt::format("{}\\{}", domain, user);
      }
    }
    ::CloseHandle(token);
  }
  return std::make_shared<native_service_account>(name, std::move(sid));
}
