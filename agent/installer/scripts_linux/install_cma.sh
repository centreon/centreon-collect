#!/bin/bash
#===============================================================================
# Copyright 2026 Centreon
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
# 
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# For more information : contact@centreon.com
#===============================================================================
#
# Description:
#   This script automates Step 3 (Host Preparation) of the Centreon CMA setup.
#   It handles OS detection, repository configuration, agent installation,
#   and configuration file creation.
#
# Supported Operating Systems:
#   - Alma Linux 8 / 9 / 10
#   - RHEL 8 / 9
#   - Oracle Linux 8 / 9
#   - Debian 11 / 12 / 13
#   - Ubuntu 22.04 / 24.04
#
# Usage:
#   ./install_cma.sh [OPTIONS]
#
# Options:
#   -e, --endpoint       Poller endpoint (IP:PORT or DNS:PORT) [REQUIRED]
#   -t, --token          Authentication token (can be entered interactively if not provided)
#   -n, --host           Host name as defined in Centreon (default: system hostname)
#   -v, --version        Centreon version series, e.g. 26.10, 25.10 or 24.10 (default: 26.10)
#                        "-latest" is accepted. The latest agent of the series is installed.
#   -c, --encryption     Encryption mode: full, insecure, or no (default: no)
#   -r, --reverse        Enable poller-initiated (reversed) connection mode
#   -a, --ca       Path to CA certificate file (required if encryption=full/insecure, non-reverse)
#   -N, --common-name        CA common name (optional, used with encryption=full/insecure)
#   -C, --cert           Path to public certificate file (required if encryption=full/insecure, reverse mode)
#   -k, --key            Path to private key file (required if encryption=full/insecure, reverse mode)
#   -f, --fingerprint    Certificate fingerprint for validation
#   -T, --log-type       Log type: file, stdout (default: file)
#   -L, --log-file       Log file path (default: /var/log/centreon-monitoring-agent/centagent.log)
#   -l, --log-level      Log level: off, critical, error, warning, info, debug, trace (default: info)
#   -M, --max-file-size  Maximum log file size in bytes (used with log-type=file)
#   -m, --max-number     Maximum number of log files for rotation (used with log-type=file)
#   -x, --custom-check-file   Path to custom check configuration file
#   -p, --components     Comma-separated list of components to install: agent,plugins (default: agent,plugins)
#   -H, --host-template  Host template to use in Centreon (optional , default : OS-Linux-Centreon-Monitoring-Agent-custom)
#   -u, --updateonly     Upgrade an existing installation only (see below)
#   -d, --dry-run        Show what would be done without making changes
#   -h, --help           Display this help message
#
# Update-only mode (-u, --updateonly):
#   Upgrades the centreon-monitoring-agent package of an existing installation and
#   restarts the service. It requires the installed package and
#   /etc/centreon-monitoring-agent/centagent.json, does not need --endpoint or
#   --token, never rewrites centagent.json, and does not
#   run a system-wide update. Plugins are left untouched unless -p asks for them.
#
# Examples:
#   # Basic installation (agent connects to poller)
#   ./install_cma.sh -e "192.168.1.100:4317" -t "my-auth-token"
#
#   # Installation with plugins and custom hostname
#   ./install_cma.sh -e "poller.example.com:4317" -t "my-token" -n "web-server-01" -p "agent,plugins"
#
#   # Installation with full encryption (agent-initiated)
#   ./install_cma.sh -e "192.168.1.100:4317" -t "my-token" -c full -a /path/to/ca.crt
#
#   # Installation with reverse mode and TLS (poller-initiated)
#   ./install_cma.sh -e "0.0.0.0:4317" -t "my-token" -r -c full -C /path/to/cert.crt -k /path/to/key.key
#
#   # Installation with custom logging settings
#   ./install_cma.sh -e "192.168.1.100:4317" -t "my-token" -T file -L /var/log/agent.log -l debug -M 10 -m 5
#
#   # Upgrade an existing agent, keeping its configuration
#   ./install_cma.sh --updateonly
#
#===============================================================================

set -euo pipefail

#===============================================================================
# CONFIGURATION VARIABLES
#===============================================================================

# Script metadata
readonly SCRIPT_NAME="$(basename "$0")"
readonly SCRIPT_VERSION="1.0.0"

# Default values
DEFAULT_CENTREON_VERSION="26.10"
DEFAULT_ENCRYPTION="full"
DEFAULT_LOG_LEVEL="error"
DEFAULT_LOG_TYPE="file"
DEFAULT_LOG_FILE="/var/log/centreon-monitoring-agent/centagent.log"
DEFAULT_MAX_FILE_SIZE="10"
DEFAULT_MAX_NUMBER="10"
DEFAULT_HOST_TEMPLATE="OS-Linux-Centreon-Monitoring-Agent-custom"

# Configuration paths
readonly CONFIG_DIR="/etc/centreon-monitoring-agent"
readonly CONFIG_FILE="${CONFIG_DIR}/centagent.json"

# Colors for output
readonly RED='\033[0;31m'
readonly GREEN='\033[0;32m'
readonly YELLOW='\033[1;33m'
readonly BLUE='\033[0;34m'
readonly NC='\033[0m' # No Color

# Global variables (set by command line arguments)
ENDPOINT=""
TOKEN=""
HOSTNAME_CENTREON=""
HOST_TEMPLATE="${DEFAULT_HOST_TEMPLATE}"
CENTREON_VERSION="${DEFAULT_CENTREON_VERSION}"
ENCRYPTION="${DEFAULT_ENCRYPTION}"
REVERSE_MODE=false
CA_CERT=""
CA_COMMON_NAME=""
PUBLIC_CERT=""
PRIVATE_KEY=""
FINGERPRINT=""
LOG_TYPE="${DEFAULT_LOG_TYPE}"
LOG_FILE="${DEFAULT_LOG_FILE}"
LOG_LEVEL="${DEFAULT_LOG_LEVEL}"
MAX_FILE_SIZE="${DEFAULT_MAX_FILE_SIZE}"
MAX_NUMBER="${DEFAULT_MAX_NUMBER}"
CUSTOM_CHECK_FILE=""
COMPONENTS="agent,plugins"
DRY_RUN=false
UPDATE_ONLY=false
COMPONENTS_GIVEN=false
OUTPUT_CONFIG=false
GITHUB_TOKEN="${GITHUB_TOKEN:-}"  # Optional GitHub token for API authentication

# Detected OS information
OS_ID=""
OS_VERSION=""
OS_VERSION_MAJOR=""
PKG_MANAGER=""
OS_ARCH=""

#===============================================================================
# UTILITY FUNCTIONS
#===============================================================================

log_info() {
    echo -e "${BLUE}[INFO]${NC} $1" >&2
}

log_warn() {
    echo -e "${YELLOW}[WARN]${NC} $1" >&2
}

log_error() {
    echo -e "${RED}[ERROR]${NC} $1" >&2
}
log_success() {
    echo -e "${GREEN}[SUCCESS]${NC} $1" >&2
}

die() {
    log_error "$1"
    exit 1
}

show_help() {
    cat << EOF
Centreon Monitoring Agent (CMA) Automated Installation Script v${SCRIPT_VERSION}

USAGE:
    ${SCRIPT_NAME} [OPTIONS]

REQUIRED OPTIONS (not with --updateonly):
    -e, --endpoint <IP:PORT>      Poller endpoint (e.g., 192.168.1.100:4317)

OPTIONAL OPTIONS:
    -t, --token <TOKEN>           Authentication token (can be entered interactively if not provided)
    -n, --host <NAME>             Host name as defined in Centreon (default: system hostname)
    -v, --version <VERSION>       Centreon version series, e.g. 26.10, 25.10 or 24.10 (default: ${DEFAULT_CENTREON_VERSION})
                                  "-latest" is accepted. The latest agent of the series is installed.
    -c, --encryption <MODE>       Encryption mode: full, insecure, or no (default: ${DEFAULT_ENCRYPTION})
    -r, --reverse                 Enable poller-initiated (reversed) connection mode
    -a, --ca <PATH>               Path to CA certificate file (used with encryption=full/insecure)
    -N, --common-name <NAME>      CA common name (optional, used with encryption=full/insecure)
    -C, --cert <PATH>             Path to public certificate file (required for TLS in reverse mode)
    -k, --key <PATH>              Path to private key file (required for TLS in reverse mode)
    -f, --fingerprint <STRING>    Certificate fingerprint for validation
    -T, --log-type <TYPE>         Log type: file, stdout (default: ${DEFAULT_LOG_TYPE})
    -L, --log-file <PATH>         Log file path (default: ${DEFAULT_LOG_FILE})
    -l, --log-level <LEVEL>       Log level: off, critical, error, warning, info, debug, trace (default: ${DEFAULT_LOG_LEVEL})
    -M, --max-file-size <BYTES>   Maximum log file size in bytes (used with log-type=file)
    -m, --max-number <NUM>        Maximum number of log files for rotation
    -x, --custom-check-file <PATH>     Path to custom check configuration file
    -p, --components <LIST>       Comma-separated list of components to install: agent,plugins (default: agent,plugins)
    -H, --host-template <STRING>    Host template to use in Centreon (optional)
    -u, --updateonly              Upgrade the agent of an existing installation: keeps ${CONFIG_FILE},
                                  needs no --endpoint or --token, no system-wide update; the agent
                                  package must be installed. Plugins are updated only with -p
    -d, --dry-run                 Show what would be done without making changes
    -h, --help                    Display this help message

EXAMPLES:
    # Basic installation
    ${SCRIPT_NAME} -e "192.168.1.100:4317" -t "my-auth-token"

    # Installation with plugins and custom hostname
    ${SCRIPT_NAME} -e "poller.example.com:4317" -t "my-token" -n "web-server-01" -p "agent,plugins"

    # Installation with full encryption (agent-initiated)
    ${SCRIPT_NAME} -e "192.168.1.100:4317" -t "my-token" -c full -a /path/to/ca.crt

    # Installation with reverse mode and TLS (poller-initiated)
    ${SCRIPT_NAME} -e "0.0.0.0:4317" -t "my-token" -r -c full -C /path/to/cert.crt -k /path/to/key.key

    # Installation with custom logging settings
    ${SCRIPT_NAME} -e "192.168.1.100:4317" -t "my-token" -T file -L /var/log/agent.log -l debug -M 10485760 -m 5

    # Upgrade an existing agent, keeping its configuration
    ${SCRIPT_NAME} --updateonly

SUPPORTED OPERATING SYSTEMS:
    - Alma Linux 8 / 9 / 10
    - RHEL 8 / 9
    - Oracle Linux 8 / 9
    - Debian 11 / 12 / 13
    - Ubuntu 22.04 / 24.04

EOF
}

#===============================================================================
# VALIDATION FUNCTIONS
#===============================================================================

validate_root() {
    # Skip root check in dry-run mode (for testing)
    if [[ "${DRY_RUN}" == "true" ]]; then
        return 0
    fi
    
    if [[ $EUID -ne 0 ]]; then
        die "This script must be run as root. Please use sudo or run as root user."
    fi
}

validate_required_params() {
    local errors=0

    # An update keeps the existing configuration: only the version series matters
    if [[ "${UPDATE_ONLY}" == "true" ]]; then
        if [[ ! "${CENTREON_VERSION}" =~ ^[0-9]+\.[0-9]+$ ]]; then
            die "Invalid version: ${CENTREON_VERSION}. Expected a Centreon version series such as 26.10, 25.10 or 24.10"
        fi
        return 0
    fi

    # Validate endpoint is provided
    if [[ -z "${ENDPOINT}" ]]; then
        log_error "Missing required parameter: --endpoint"
        errors=$((errors + 1))
    else
        # Validate endpoint format (host:port)
        validate_endpoint_format "${ENDPOINT}" || errors=$((errors + 1))
    fi

    # Validate the version series: it selects the GitHub tags of the agent
    if [[ ! "${CENTREON_VERSION}" =~ ^[0-9]+\.[0-9]+$ ]]; then
        log_error "Invalid version: ${CENTREON_VERSION}. Expected a Centreon version series such as 26.10, 25.10 or 24.10"
        errors=$((errors + 1))
    fi

    # Check if token is missing before generating config
    if [[ -z "${TOKEN}" ]]; then
        log_warn "Authentication token is missing"
        log_info "Retrieve an authentication token from “Administration > Authentication Tokens” and paste it here"
        echo -n "Please enter the authentication token: "
        read -r TOKEN
        
        # Validate token after user input
        if [[ -z "${TOKEN}" ]]; then
            die "Installation stopped: Authentication token is required"
        fi
        log_info "Token provided successfully"
    fi

    # Validate encryption-related parameters based on mode
    if [[ "${ENCRYPTION}" == "full" || "${ENCRYPTION}" == "insecure" ]]; then
        if [[ "${REVERSE_MODE}" == "true" ]]; then
            # Reverse (poller-initiated) mode requires cert and key
            if [[ -z "${PUBLIC_CERT}" ]]; then
                log_error "Public certificate path (--cert) is required when encryption is '${ENCRYPTION}' in reverse mode"
                errors=$((errors + 1))
            elif [[ ! -f "${PUBLIC_CERT}" ]]; then
                log_error "Public certificate file not found: ${PUBLIC_CERT}"
                errors=$((errors + 1))
            fi

            if [[ -z "${PRIVATE_KEY}" ]]; then
                log_error "Private key path (--key) is required when encryption is '${ENCRYPTION}' in reverse mode"
                errors=$((errors + 1))
            elif [[ ! -f "${PRIVATE_KEY}" ]]; then
                log_error "Private key file not found: ${PRIVATE_KEY}"
                errors=$((errors + 1))
            fi
        else
            # Non-reverse (agent-initiated) mode - CA is optional but validate if provided
            if [[ -n "${CA_CERT}" && ! -f "${CA_CERT}" ]]; then
                log_error "CA certificate file not found: ${CA_CERT}"
                errors=$((errors + 1))
            fi
        fi
    fi

    # Validate log type and related parameters
    if [[ "${LOG_TYPE}" == "file" ]]; then
        if [[ -z "${LOG_FILE}" ]]; then
            log_error "Log file path (--log-file) is required when log-type is 'file'"
            errors=$((errors + 1))
        else
            validate_path_format "${LOG_FILE}" "log file" || errors=$((errors + 1))
        fi
    fi

    # Validate max-file-size is a positive integer if provided
    if [[ -n "${MAX_FILE_SIZE}" ]]; then
        validate_positive_integer "${MAX_FILE_SIZE}" "max-file-size" || errors=$((errors + 1))
    fi

    # Validate max-number is a positive integer if provided
    if [[ -n "${MAX_NUMBER}" ]]; then
        validate_positive_integer "${MAX_NUMBER}" "max-number" || errors=$((errors + 1))
    fi

    # Validate custom check file exists if provided
    if [[ -n "${CUSTOM_CHECK_FILE}" && ! -f "${CUSTOM_CHECK_FILE}" ]]; then
        log_error "Custom check file not found: ${CUSTOM_CHECK_FILE}"
        errors=$((errors + 1))
    fi

    if [[ ${errors} -gt 0 ]]; then
        echo ""
        exit 1
    fi
}

# Validates endpoint format (host:port)
# Returns 0 if valid, 1 if invalid
validate_endpoint_format() {
    local endpoint="$1"
    local host port

    # Check for colon separator
    if [[ "${endpoint}" != *":"* ]]; then
        log_error "Invalid endpoint format: '${endpoint}'. Expected format: 'host:port' (e.g., '192.168.1.100:4317')"
        return 1
    fi

    # Extract host and port
    host="${endpoint%:*}"
    port="${endpoint##*:}"

    # Validate host is not empty
    if [[ -z "${host}" ]]; then
        log_error "Invalid endpoint: missing host in '${endpoint}'"
        return 1
    fi

    # Validate host contains only allowed characters (alphanumeric, dots, hyphens, underscores)
    if [[ ! "${host}" =~ ^[a-zA-Z0-9._-]+$ ]]; then
        log_error "Invalid endpoint: host '${host}' contains invalid characters. Allowed: alphanumeric, '.', '-', '_'"
        return 1
    fi

    # Validate port is not empty
    if [[ -z "${port}" ]]; then
        log_error "Invalid endpoint: missing port in '${endpoint}'"
        return 1
    fi

    # Validate port is numeric
    if [[ ! "${port}" =~ ^[0-9]+$ ]]; then
        log_error "Invalid endpoint: port '${port}' must contain only digits (0-9)"
        return 1
    fi

    # Validate port range (1-65535)
    if [[ "${port}" -lt 1 || "${port}" -gt 65535 ]]; then
        log_error "Invalid endpoint: port '${port}' must be between 1 and 65535"
        return 1
    fi

    return 0
}

# Validates that a path is in proper format (absolute path for Linux)
# Returns 0 if valid, 1 if invalid
validate_path_format() {
    local path="$1"
    local description="${2:-path}"

    # Check if path is absolute (starts with /)
    if [[ ! "${path}" =~ ^/ ]]; then
        log_error "Invalid ${description}: '${path}' must be an absolute path (starting with /)"
        return 1
    fi

    # Check for invalid characters in path
    if [[ "${path}" =~ [[:cntrl:]] ]]; then
        log_error "Invalid ${description}: '${path}' contains invalid control characters"
        return 1
    fi

    return 0
}

# Validates that a value is a positive integer
# Returns 0 if valid, 1 if invalid
validate_positive_integer() {
    local value="$1"
    local param_name="${2:-value}"

    if [[ ! "${value}" =~ ^[0-9]+$ ]]; then
        log_error "Invalid ${param_name}: '${value}' must be a positive integer"
        return 1
    fi

    if [[ "${value}" -eq 0 ]]; then
        log_error "Invalid ${param_name}: '${value}' must be greater than 0"
        return 1
    fi

    return 0
}

validate_log_level() {
    local level="$1"
    case "${level}" in
        critical|error|warning|info|debug|trace)
            return 0
            ;;
        *)
            die "Invalid log level: ${level}. Must be one of: off, critical, error, warning, info, debug, trace"
            ;;
    esac
}

validate_log_type() {
    local log_type="$1"
    case "${log_type}" in
        file|stdout)
            return 0
            ;;
        *)
            die "Invalid log type: ${log_type}. Must be 'file' or 'stdout'"
            ;;
    esac
}

validate_encryption() {
    local mode="$1"
    case "${mode}" in
        full|insecure|no)
            return 0
            ;;
        *)
            die "Invalid encryption mode: ${mode}. Must be 'full', 'insecure', or 'no'"
            ;;
    esac
}

#===============================================================================
# OS DETECTION FUNCTIONS
#===============================================================================

detect_os() {
    log_info "Detecting operating system..."

    if [[ ! -f /etc/os-release ]]; then
        die "Cannot detect OS: /etc/os-release not found"
    fi

    # Source the os-release file
    # shellcheck source=/dev/null
    . /etc/os-release

    OS_ID="${ID}"
    OS_VERSION="${VERSION_ID}"
    OS_VERSION_MAJOR="${VERSION_ID%%.*}"

    log_info "Detected: ${PRETTY_NAME:-${OS_ID} ${OS_VERSION}}"

    # Detect architecture
    OS_ARCH="$(uname -m)"
    log_info "Architecture: ${OS_ARCH}"

    # In dry-run mode, skip OS detection (for testing)
    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "Skipping OS detection (dry-run mode)"
        return 0
    fi

    # Validate supported OS
    validate_os_support

    # Determine package manager
    determine_package_manager
}

validate_os_support() {
    local supported=false

    case "${OS_ID}" in
        almalinux|rhel|ol)
            if [[ "${OS_VERSION_MAJOR}" == "8" || "${OS_VERSION_MAJOR}" == "9" || "${OS_VERSION_MAJOR}" == "10" ]]; then
                supported=true
            fi
            ;;
        debian)
            if [[ "${OS_VERSION_MAJOR}" == "11" || "${OS_VERSION_MAJOR}" == "12" || "${OS_VERSION_MAJOR}" == "13" ]]; then
                supported=true
            fi
            ;;
        ubuntu)
            if [[ "${OS_VERSION}" == "22.04" || "${OS_VERSION}" == "24.04" ]]; then
                supported=true
            fi
            ;;
    esac

    if [[ "${supported}" != "true" ]]; then
        die "Unsupported operating system: ${OS_ID} ${OS_VERSION}
            Supported systems:
            - Alma/RHEL/Oracle 8, 9, or 10
            - Debian 11, 12, or 13
            - Ubuntu 22.04 or 24.04"
    fi

    log_info "Operating system is supported"
}

determine_package_manager() {
    case "${OS_ID}" in
        almalinux|rhel|ol)
            if command -v dnf &> /dev/null; then
                PKG_MANAGER="dnf"
            elif command -v yum &> /dev/null; then
                PKG_MANAGER="yum"
            else
                die "Neither dnf nor yum found on this system"
            fi
            ;;
        debian|ubuntu)
            if command -v apt &> /dev/null; then
                PKG_MANAGER="apt"
            else
                die "apt-get not found on this system"
            fi
            ;;
        *)
            die "Cannot determine package manager for OS: ${OS_ID}"
            ;;
    esac

    log_info "Package manager: ${PKG_MANAGER}"
}

ensure_installed_tools() {
    local missing_packages=()
    
    #update (mandatory in order to have needed glibc version)
    # An update-only run installs the agent package alone: its dependencies are resolved by the package manager
    case "${PKG_MANAGER}" in
        dnf|yum)
            if [[ "${UPDATE_ONLY}" != "true" ]]; then
                ${PKG_MANAGER} update -y
            fi
            ;;
        apt)
            apt-get update -qq
            ;;
    esac

    # Check which tools are missing
    command -v curl &> /dev/null || missing_packages+=("curl")
    command -v hostname &> /dev/null || missing_packages+=("hostname")
    
    #add mandatory packages
    if [[ "${PKG_MANAGER}" == "apt" ]]; then
        command -v gpg &> /dev/null || missing_packages+=("gnupg")
        dpkg -s lsb-release &> /dev/null || missing_packages+=("lsb-release")
        dpkg -s ca-certificates &> /dev/null || missing_packages+=("ca-certificates")
        dpkg -s apt-transport-https &> /dev/null || missing_packages+=("apt-transport-https")
        dpkg -s wget &> /dev/null || missing_packages+=("wget")
        dpkg -s gnupg2 &> /dev/null || missing_packages+=("gnupg2")
        if [[ ${OS_VERSION_MAJOR} -le 12 ]]; then
            dpkg -s software-properties-common &> /dev/null || missing_packages+=("software-properties-common")
        fi
    else
        rpm -ql procps-ng &> /dev/null || missing_packages+=("procps-ng")
    fi
    
    # If all tools are installed, return early
    if [[ ${#missing_packages[@]} -eq 0 ]]; then
        log_info "All required tools are already installed"
        return 0
    fi
    
    log_info "Installing missing tools: ${missing_packages[*]}"
    
    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would install: ${missing_packages[*]}"
        return 0
    fi
    
    # Install all missing packages in a single command
    case "${PKG_MANAGER}" in
        dnf|yum)
            ${PKG_MANAGER} install -qq -y "${missing_packages[@]}" || die "Failed to install packages: ${missing_packages[*]}"
            ;;
        apt)
            apt-get install -qq -y "${missing_packages[@]}" || die "Failed to install packages: ${missing_packages[*]}"
            ;;
    esac
    
    log_info "Required tools installed successfully"
}

#===============================================================================
# REPOSITORY CONFIGURATION FUNCTIONS
#===============================================================================
readonly GITHUB_API_URL="https://api.github.com/repos/centreon/centreon-collect"
readonly GITHUB_RELEASE_URL="https://github.com/centreon/centreon-collect/releases/download"

# Helper function to make GitHub API calls with optional authentication
# Prints the response body. Any failure stops the script: a failed call must
# never be read as an empty result. Callers run it in a command substitution,
# which ignores set -e, so they propagate the failure with "|| exit 1".
# Usage: github_api_call <url>
github_api_call() {
    local url="$1"
    local curl_args=(-sSL -w '\n%{http_code}')
    local response
    local curl_exit=0
    local status
    local body
    local message

    if [[ -n "${GITHUB_TOKEN}" ]]; then
        log_info "Using authenticated GitHub API request"
        curl_args+=(-H "Authorization: token ${GITHUB_TOKEN}")
    fi

    response=$(curl "${curl_args[@]}" "${url}") || curl_exit=$?
    if [[ ${curl_exit} -ne 0 ]]; then
        die "GitHub API call failed for ${url} (no response, curl exit code ${curl_exit})"
    fi

    # The last line is the HTTP status written by -w
    status="${response##*$'\n'}"
    body="${response%$'\n'*}"

    if [[ "${status}" != "200" ]]; then
        message=$(grep -m1 -o '"message": *"[^"]*"' <<< "${body}" | cut -d'"' -f4) || true
        log_error "GitHub API call failed for ${url} (HTTP ${status})${message:+: ${message}}"
        if [[ "${status}" == "403" || "${status}" == "429" ]]; then
            if [[ -n "${GITHUB_TOKEN}" ]]; then
                log_error "Check that GITHUB_TOKEN is valid, or retry later."
            else
                log_error "GitHub allows 60 unauthenticated API calls per hour per IP address: retry later,"
                log_error "or set the GITHUB_TOKEN environment variable to raise the limit:"
                log_error "  export GITHUB_TOKEN=\"your_github_personal_access_token\""
                log_error "  sudo -E ${SCRIPT_NAME} [options]"
                log_error "Create a token at: https://github.com/settings/tokens"
                log_error "No special permissions are needed for public repositories."
            fi
        fi
        exit 1
    fi

    printf '%s\n' "${body}"
}

# Get the latest CMA version tag of a Centreon version series
# Usage: get_latest_cma_version <series>   (e.g., "26.10")
# Returns: The highest centreon-monitoring-agent-<series>.<patch> tag
#          (e.g., "centreon-monitoring-agent-26.10.1")
get_latest_cma_version() {
    local series="$1"
    local prefix="centreon-monitoring-agent-${series}."
    local tag_regex="^${prefix//./\\.}[0-9]+$"

    # Search through paginated results to find the CMA tag
    # Keep searching until we find the tag or reach the last page (less than 100 items)
    local cma_tag=""
    local page=1
    local page_content
    local item_count

    while [[ -z "${cma_tag}" ]]; do
        log_info "Searching for CMA tag in page ${page}..."
        page_content=$(github_api_call "${GITHUB_API_URL}/tags?per_page=100&page=${page}") || exit 1

        # Keep <series>.<patch> tags only: 25.1 must not match 25.10.0
        cma_tag=$(grep -o '"name": *"[^"]*"' <<< "${page_content}" | cut -d'"' -f4 \
            | grep -E "${tag_regex}" | sort -rV | head -1) || true

        # If we found the tag, exit the loop
        if [[ -n "${cma_tag}" ]]; then
            break
        fi

        # Count items in this page (count "name" fields in the JSON array)
        item_count=$(grep -c '"name":' <<< "${page_content}") || true

        # If we found fewer than 100 items, this is the last page
        if [[ ${item_count} -lt 100 ]]; then
            log_info "Reached last page (${item_count} items)"
            break
        fi

        page=$((page + 1))
    done

    if [[ -z "${cma_tag}" ]]; then
        die "No ${prefix}<patch> tag found in centreon/centreon-collect: check the version given with --version (for example ${DEFAULT_CENTREON_VERSION})"
    fi

    log_info "Latest CMA version: ${cma_tag}"
    echo "${cma_tag}"
}

# Build the download URL for CMA package based on OS type and CMA version
# Usage: build_download_url <cma_version> <os_type>
# os_type: "rpm" for RHEL-based, "deb" for Debian/Ubuntu
build_download_url() {
    local cma_version="$1"
    local os_type="$2"
    local version_number="${cma_version#centreon-monitoring-agent-}"  # Remove prefix
    local el_version="${OS_VERSION_MAJOR}"
    
    # Determine architecture suffix for package naming
    local arch_suffix
    case "${OS_ARCH}" in
        x86_64)
            arch_suffix="amd64"  # For DEB packages
            ;;
        aarch64|arm64)
            arch_suffix="arm64"
            ;;
        *)
            die "Unsupported architecture: ${OS_ARCH}. Only x86_64 and ARM64 are supported."
            ;;
    esac
    
    case "${os_type}" in
        rpm)
            # Format: centreon-monitoring-agent-25.10.1-1.el8.x86_64.rpm
            # Note:  right now : RPM packages only available for x86_64
            if [[ "${OS_ARCH}" != "x86_64" ]]; then
                die "RPM packages are only available for x86_64 architecture. Current: ${OS_ARCH}"
            fi
            echo "${GITHUB_RELEASE_URL}/${cma_version}/centreon-monitoring-agent-${version_number}-1.el${el_version}.x86_64.rpm"
            ;;
        deb)
            # Format: centreon-monitoring-agent_25.10.1-1+deb12u1_amd64.deb
            # Or: centreon-monitoring-agent_25.10.2-1-0ubuntu.22.04_amd64.deb
            local deb_version
            case "${OS_ID}" in
                debian)
                    case "${OS_VERSION_MAJOR}" in
                        11) deb_version="${version_number}-1+deb11u1" ;;
                        12) deb_version="${version_number}-1+deb12u1" ;;
                        13) deb_version="${version_number}-1+deb13u1" ;;
                    esac
                    ;;
                ubuntu)
                    case "${OS_VERSION}" in
                        22.04) deb_version="${version_number}-1-0ubuntu.22.04" ;;
                        24.04) deb_version="${version_number}-1-0ubuntu.24.04" ;;
                    esac
                    ;;
            esac
            echo "${GITHUB_RELEASE_URL}/${cma_version}/centreon-monitoring-agent_${deb_version}_${arch_suffix}.deb"
            ;;
    esac
}

# Base URL for all Centreon packages
readonly CENTREON_PACKAGES_BASE_URL="https://packages.centreon.com"
readonly CENTREON_GPG_KEY_URL="https://apt-key.centreon.com"

# Get the codename for Debian/Ubuntu distributions
get_distro_codename() {
    case "${OS_ID}" in
        debian)
            case "${OS_VERSION_MAJOR}" in
                11) echo "bullseye" ;;
                12) echo "bookworm" ;;
                13) echo "trixie" ;;
            esac
            ;;
        ubuntu)
            case "${OS_VERSION}" in
                22.04) echo "jammy" ;;
                24.04) echo "noble" ;;
            esac
            ;;
    esac
}

configure_plugins_repo_rhel() {
    local el_version="${OS_VERSION_MAJOR}"
    local plugins_base_url="${CENTREON_PACKAGES_BASE_URL}/rpm-plugins/el${el_version}"
    local gpg_key_url="https://yum-gpg.centreon.com/RPM-GPG-KEY-CES"

    log_info "Configuring Centreon plugins repository for EL${el_version}..."

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would configure Centreon plugins repo for EL${el_version}"
        return 0
    fi

    # Install dnf-plugins-core and EPEL repository
    ${PKG_MANAGER} install -qq -y dnf-plugins-core epel-release 2>/dev/null || true

    # Enable PowerTools/CRB
    if [[ "${el_version}" == "8" ]]; then
        ${PKG_MANAGER} config-manager --set-enabled powertools 2>/dev/null || true
    elif [[ "${el_version}" == "9" || "${el_version}" == "10" ]]; then
        ${PKG_MANAGER} config-manager --set-enabled crb 2>/dev/null || true
    fi

    # Create plugins repository file
    cat > /etc/yum.repos.d/centreon-plugins.repo << EOF
[centreon-plugins-stable]
name=Centreon plugins repository.
baseurl=${plugins_base_url}/stable/\$basearch/
enabled=1
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1

[centreon-plugins-stable-noarch]
name=Centreon plugins repository.
baseurl=${plugins_base_url}/stable/noarch/
enabled=1
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1

[centreon-plugins-testing]
name=Centreon plugins repository. (UNSUPPORTED)
baseurl=${plugins_base_url}/testing/\$basearch/
enabled=0
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1

[centreon-plugins-testing-noarch]
name=Centreon plugins repository. (UNSUPPORTED)
baseurl=${plugins_base_url}/testing/noarch/
enabled=0
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1

[centreon-plugins-unstable]
name=Centreon plugins repository. (UNSUPPORTED)
baseurl=${plugins_base_url}/unstable/\$basearch/
enabled=0
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1

[centreon-plugins-unstable-noarch]
name=Centreon plugins repository. (UNSUPPORTED)
baseurl=${plugins_base_url}/unstable/noarch/
enabled=0
gpgcheck=1
gpgkey=${gpg_key_url}
module_hotfixes=1
EOF

    log_info "Centreon plugins repository configured successfully"
}

configure_plugins_repo_debian() {
    local codename
    local plugins_prefix
    local plugins_repo

    codename=$(get_distro_codename)
    
    # Debian uses apt-plugins-stable, Ubuntu uses ubuntu-plugins-stable
    [[ "${OS_ID}" == "ubuntu" ]] && plugins_prefix="ubuntu-plugins-stable" || plugins_prefix="apt-plugins-stable"
    plugins_repo="deb ${CENTREON_PACKAGES_BASE_URL}/${plugins_prefix}/ ${codename} main"

    log_info "Configuring Centreon plugins repository for ${OS_ID} ${codename}..."

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would configure Centreon plugins repo for ${OS_ID} ${codename}"
        return 0
    fi

    # Import Centreon GPG key
    log_info "Importing Centreon GPG key..."
    curl -fsSL "${CENTREON_GPG_KEY_URL}" | gpg --dearmor | tee /etc/apt/trusted.gpg.d/centreon.gpg > /dev/null 2>&1 \
        || die "Failed to import Centreon GPG key"

    # Add plugins repository
    echo "${plugins_repo}" > /etc/apt/sources.list.d/centreon-plugins.list

    apt-get update -qq

    log_info "Centreon plugins repository configured successfully"
}

#===============================================================================
# INSTALLATION FUNCTIONS
#===============================================================================

# An update needs the installed agent package and its configuration file
validate_existing_installation() {
    local installed=false
    case "${PKG_MANAGER}" in
        dnf|yum) rpm -q centreon-monitoring-agent &> /dev/null && installed=true ;;
        apt) dpkg -s centreon-monitoring-agent &> /dev/null && installed=true ;;
    esac

    local problem=""
    if [[ "${installed}" != "true" ]]; then
        problem="the centreon-monitoring-agent package is not installed"
    elif [[ ! -f "${CONFIG_FILE}" ]]; then
        problem="${CONFIG_FILE} not found"
    fi
    [[ -z "${problem}" ]] && return 0

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_warn "[DRY-RUN] --updateonly would fail: ${problem}"
        return 0
    fi
    die "Cannot update: ${problem}. Run ${SCRIPT_NAME} without --updateonly to install the agent."
}

install_cma_agent() {
    # Check if "agent" is in the COMPONENTS list
    if [[ ! "${COMPONENTS}" =~ (^|,)agent(,|$) ]]; then
        return 0
    fi

    if [[ "${UPDATE_ONLY}" == "true" ]]; then
        log_info "Updating Centreon Monitoring Agent..."
    else
        log_info "Installing Centreon Monitoring Agent..."
    fi

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would download and install centreon-monitoring-agent package from GitHub"
        return 0
    fi

    # Get the latest CMA version from GitHub
    local cma_version
    cma_version=$(get_latest_cma_version "${CENTREON_VERSION}") || exit 1
    
    # Build download URL based on OS type
    local download_url
    local package_file
    local os_type
    
    case "${PKG_MANAGER}" in
        dnf|yum)
            os_type="rpm"
            download_url=$(build_download_url "${cma_version}" "rpm")
            package_file="/tmp/centreon-monitoring-agent.rpm"
            ;;
        apt)
            os_type="deb"
            download_url=$(build_download_url "${cma_version}" "deb")
            package_file="/tmp/centreon-monitoring-agent.deb"
            ;;
    esac
    
    log_info "Downloading from: ${download_url}"
    
    # Download the package
    if ! curl -fSL "${download_url}" -o "${package_file}"; then
        die "Failed to download CMA package from ${download_url}"
    fi
    
    log_info "Package downloaded successfully"
    
    # Install the package
    case "${PKG_MANAGER}" in
        dnf|yum)
            ${PKG_MANAGER} install -qq -y "${package_file}" \
                || die "Failed to install centreon-monitoring-agent"
            ;;
        apt)
            apt install -qq -y "${package_file}" \
                || die "Failed to install centreon-monitoring-agent"
            ;;
    esac
    
    # Clean up downloaded package
    rm -f "${package_file}"

    # Verify installation
    if ! command -v centagent &> /dev/null; then
        die "Installation verification failed: centagent command not found"
    fi

    log_success "Centreon Monitoring Agent installed successfully"
}

install_centreon_plugins() {
    # Check if "plugin" is in the COMPONENTS list
    if [[ ! "${COMPONENTS}" =~ (^|,)plugins(,|$) ]]; then
        return 0
    fi

    log_info "Installing Centreon plugins..."

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would install Centreon plugins"
        return 0
    fi

    if [ ! -d "/var/lib/centreon/centplugins" ]; then
        mkdir -p /var/lib/centreon/centplugins
        chown centreon-monitoring-agent: /var/lib/centreon/centplugins
    fi
    
    case "${PKG_MANAGER}" in
        dnf|yum)
            configure_plugins_repo_rhel
            ${PKG_MANAGER} install -qq -y centreon-plugin-Operatingsystems-Linux-Local.noarch \
                || log_warn "Failed to install Linux local plugin (may already be installed)"
            ;;
        apt)
            configure_plugins_repo_debian
            apt-get install -qq -y centreon-plugin-operatingsystems-linux-local \
                || log_warn "Failed to install Linux local plugin (may already be installed)"
            ;;
    esac

    # Verify plugin installation (check if the plugin file exists)
    local plugin_path="/usr/lib/centreon/plugins"
    # if /usr/lib/centreon/plugins/centreon_linux_local.pl exists.

    if [[ ! -f "${plugin_path}/centreon_linux_local.pl" ]]; then
        log_error "Plugin installation verification failed: ${plugin_path}/centreon_linux_local.pl not found"
        log_error "Please check the repository configuration and package availability for your OS."
        exit 1
    else
        log_success "Plugins installed successfully"
    fi
}

#===============================================================================
# CONFIGURATION FUNCTIONS
#===============================================================================

create_config_file() {
    log_info "Creating configuration file: ${CONFIG_FILE}"

    # Use system hostname if not specified
    local host_name="${HOSTNAME_CENTREON:-$(hostname)}"

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would create configuration file with:"
        log_info "  - Endpoint: ${ENDPOINT}"
        log_info "  - Hostname: ${host_name}"
        log_info "  - Encryption: ${ENCRYPTION}"
        log_info "  - Reverse Mode: ${REVERSE_MODE}"
        log_info "  - Log Type: ${LOG_TYPE}"
        log_info "  - Log File: ${LOG_FILE}"
        log_info "  - Log Level: ${LOG_LEVEL}"
        [[ -n "${MAX_FILE_SIZE}" ]] && log_info "  - Max File Size: ${MAX_FILE_SIZE}"
        [[ -n "${MAX_NUMBER}" ]] && log_info "  - Max Number: ${MAX_NUMBER}"
        [[ -n "${CUSTOM_CHECK_FILE}" ]] && log_info "  - Custom Check File: ${CUSTOM_CHECK_FILE}"
        return 0
    fi

    # Create config directory if it doesn't exist
    mkdir -p "${CONFIG_DIR}"

    # Generate and write configuration JSON
    generate_config_json > "${CONFIG_FILE}"

    # Set proper permissions
    chmod 0640 "${CONFIG_FILE}"
    chown centreon-monitoring-agent:centreon-monitoring-agent "${CONFIG_FILE}" 2>/dev/null

    log_info "Configuration file created successfully"
}

# Generate configuration JSON string (used for testing and actual config creation)
generate_config_json() {
    local host_name="${HOSTNAME_CENTREON:-$(hostname)}"
    local config_json
    
    config_json='{'
    config_json+=$'\n'"    \"endpoint\": \"${ENDPOINT}\","
    config_json+=$'\n'"    \"host\": \"${host_name}\","
    config_json+=$'\n'"    \"log_type\": \"${LOG_TYPE}\","
    config_json+=$'\n'"    \"log_level\": \"${LOG_LEVEL}\","

    # Add log file settings if log_type is file
    if [[ "${LOG_TYPE}" == "file" ]]; then
        config_json+=$'\n'"    \"log_file\": \"${LOG_FILE}\","
        if [[ -n "${MAX_FILE_SIZE}" ]]; then
            config_json+=$'\n'"    \"log_max_file_size\": ${MAX_FILE_SIZE},"
        fi
        if [[ -n "${MAX_NUMBER}" ]]; then
            config_json+=$'\n'"    \"log_max_files\": ${MAX_NUMBER},"
        fi
    fi

    config_json+=$'\n'"    \"encryption\": \"${ENCRYPTION}\","
    config_json+=$'\n'"    \"reversed_grpc_streaming\": ${REVERSE_MODE},"

    if [[ "${ENCRYPTION}" == "full" || "${ENCRYPTION}" == "insecure" ]]; then
        if [[ "${REVERSE_MODE}" == "true" ]]; then
            if [[ -n "${PUBLIC_CERT}" ]]; then
                config_json+=$'\n'"    \"public_cert\": \"${PUBLIC_CERT}\","
            fi
            if [[ -n "${PRIVATE_KEY}" ]]; then
                config_json+=$'\n'"    \"private_key\": \"${PRIVATE_KEY}\","
            fi
        else
            if [[ -n "${CA_CERT}" ]]; then
                config_json+=$'\n'"    \"ca_certificate\": \"${CA_CERT}\","
            fi
        fi
        if [[ -n "${CA_COMMON_NAME}" ]]; then
            config_json+=$'\n'"    \"ca_name\": \"${CA_COMMON_NAME}\","
        fi
    fi

    if [[ -n "${FINGERPRINT}" ]]; then
        config_json+=$'\n'"    \"fingerprint\": \"${FINGERPRINT}\","
    fi

    if [[ -n "${CUSTOM_CHECK_FILE}" ]]; then
        config_json+=$'\n'"    \"custom_check_file\": \"${CUSTOM_CHECK_FILE}\","
    fi

    config_json="${config_json%,}"

    if [[ -n "${TOKEN}" ]]; then
        config_json+=","
        config_json+=$'\n'"    \"token\": \"${TOKEN}\""
    fi

    if [[ -n "${HOST_TEMPLATE}" ]]; then
        config_json+=","
        config_json+=$'\n'"    \"host_template\": \"${HOST_TEMPLATE}\""
    fi

    config_json+=$'\n'"}"
    
    echo "${config_json}"
}

configure_service() {
    log_info "Configuring centagent service..."

    if [[ "${DRY_RUN}" == "true" ]]; then
        log_info "[DRY-RUN] Would enable and start centagent service"
        return 0
    fi

    # Reload systemd
    systemctl daemon-reload

    # Enable service
    systemctl enable centagent

    # Start/restart service
    systemctl restart centagent

    # Check service status
    if systemctl is-active --quiet centagent; then
        log_success "centagent service is running"
    else
        log_warn "centagent service may not be running correctly. Check with: systemctl status centagent"
    fi
}

#===============================================================================
# MAIN SCRIPT
#===============================================================================

parse_arguments() {
    while [[ $# -gt 0 ]]; do
        case "$1" in
            -e|--endpoint)
                ENDPOINT="$2"
                shift 2
                ;;
            -t|--token)
                TOKEN="$2"
                shift 2
                ;;
            -n|--host)
                HOSTNAME_CENTREON="$2"
                shift 2
                ;;
            -c|--encryption)
                ENCRYPTION="$2"
                validate_encryption "${ENCRYPTION}"
                shift 2
                ;;
            -r|--reverse)
                REVERSE_MODE=true
                shift
                ;;
            -a|--ca)
                CA_CERT="$2"
                shift 2
                ;;
            -N|--common-name)
                CA_COMMON_NAME="$2"
                shift 2
                ;;
            -C|--cert)
                PUBLIC_CERT="$2"
                shift 2
                ;;
            -k|--key)
                PRIVATE_KEY="$2"
                shift 2
                ;;
            -f|--fingerprint)
                FINGERPRINT="$2"
                shift 2
                ;;
            -T|--log-type)
                LOG_TYPE="$2"
                validate_log_type "${LOG_TYPE}"
                shift 2
                ;;
            -L|--log-file)
                LOG_FILE="$2"
                shift 2
                ;;
            -l|--log-level)
                LOG_LEVEL="$2"
                validate_log_level "${LOG_LEVEL}"
                shift 2
                ;;
            -M|--max-file-size)
                MAX_FILE_SIZE="$2"
                shift 2
                ;;
            -m|--max-number)
                MAX_NUMBER="$2"
                shift 2
                ;;
            -x|--custom-check-file)
                CUSTOM_CHECK_FILE="$2"
                shift 2
                ;;
            -v|--version)
                # Same syntax as install_cma.ps1, which accepts "26.10-latest"
                CENTREON_VERSION="${2%-latest}"
                shift 2
                ;;
            -p|--components)
                COMPONENTS="$2"
                COMPONENTS_GIVEN=true
                shift 2
                ;;
            -u|--updateonly)
                UPDATE_ONLY=true
                shift
                ;;
            -d|--dry-run)
                DRY_RUN=true
                shift
                ;;
            -H|--host-template)
                HOST_TEMPLATE="$2"
                shift 2
                ;;
            --output-config)
                OUTPUT_CONFIG=true
                shift
                ;;
            -h|--help)
                show_help
                exit 0
                ;;
            *)
                die "Unknown option: $1. Use --help for usage information."
                ;;
        esac
    done

    # An update touches the agent only, unless -p names the components
    if [[ "${UPDATE_ONLY}" == "true" && "${COMPONENTS_GIVEN}" != "true" ]]; then
        COMPONENTS="agent"
    fi
}

print_summary() {
    echo ""
    echo "========================================"
    if [[ "${UPDATE_ONLY}" == "true" ]]; then
        echo "Update Summary"
        echo "========================================"
        echo "Centreon Ver:    ${CENTREON_VERSION}"
        echo "Components:      ${COMPONENTS}"
        echo "Config File:     ${CONFIG_FILE} (kept)"
        echo "========================================"
        echo ""
        return 0
    fi
    echo "Installation Summary"
    echo "========================================"
    echo "Endpoint:        ${ENDPOINT}"
    echo "Hostname:        ${HOSTNAME_CENTREON:-$(hostname)}"
    echo "Centreon Ver:    ${CENTREON_VERSION}"
    echo "Encryption:      ${ENCRYPTION}"
    echo "Reverse Mode:    ${REVERSE_MODE}"
    echo "Log Type:        ${LOG_TYPE}"
    echo "Log File:        ${LOG_FILE}"
    echo "Log Level:       ${LOG_LEVEL}"
    [[ -n "${MAX_FILE_SIZE}" ]] && echo "Max File Size:   ${MAX_FILE_SIZE}"
    [[ -n "${MAX_NUMBER}" ]] && echo "Max Log Files:   ${MAX_NUMBER}"
    [[ -n "${CA_CERT}" ]] && echo "CA Certificate:  ${CA_CERT}"
    [[ -n "${CA_COMMON_NAME}" ]] && echo "CA Common Name:  ${CA_COMMON_NAME}"
    [[ -n "${PUBLIC_CERT}" ]] && echo "Public Cert:     ${PUBLIC_CERT}"
    [[ -n "${PRIVATE_KEY}" ]] && echo "Private Key:     ${PRIVATE_KEY}"
    [[ -n "${FINGERPRINT}" ]] && echo "Fingerprint:     ${FINGERPRINT}"
    [[ -n "${CUSTOM_CHECK_FILE}" ]] && echo "Custom Check:    ${CUSTOM_CHECK_FILE}"
    echo "Components:      ${COMPONENTS}"
    echo "Config File:     ${CONFIG_FILE}"
    echo "========================================"
    echo ""
}

main() {
    # Parse command line arguments first
    parse_arguments "$@"

    # If --output-config is specified, just output JSON and exit (for testing)
    if [[ "${OUTPUT_CONFIG}" == "true" ]]; then
        [[ "${UPDATE_ONLY}" == "true" ]] && die "--output-config cannot be used with --updateonly"
        # Validate required parameters
        validate_required_params
        # Output JSON config to stdout
        generate_config_json
        exit 0
    fi

    echo ""
    echo "========================================"
    echo "Centreon Monitoring Agent Installer"
    echo "Version: ${SCRIPT_VERSION}"
    echo "========================================"
    echo ""

    # Validate required parameters first
    validate_required_params

    # Validate root privileges
    validate_root

    # Print installation summary
    print_summary

    # Detect operating system
    detect_os

    # An update needs an existing installation
    if [[ "${UPDATE_ONLY}" == "true" ]]; then
        validate_existing_installation
    fi

    # Ensure required tools are installed
    ensure_installed_tools

    # Install CMA agent
    install_cma_agent

    # Create configuration file (an update keeps the existing one)
    if [[ "${UPDATE_ONLY}" != "true" ]]; then
        create_config_file
    fi

    # Configure and start service
    configure_service

    # Install plugins if requested
    install_centreon_plugins

    echo ""
    log_info "=== Script execution completed ==="

}

# Run main function with all arguments, unless the script is sourced by its
# tests to call its functions
if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    main "$@"
fi
