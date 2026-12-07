#
# Copyright 2026 Centreon
#
# Licensed under the Apache License, Version 2.0 (the "License"); you may not
# use this file except in compliance with the License. You may obtain a copy of
# the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
#
# For more information : contact@centreon.com
#

find_package(benchmark REQUIRED)

# Macro evaluation, family by family (see doc/engine-macros-en.md). It builds a
# poller with the real appliers, so it links Engine as ut_engine does, and
# reuses the init_config_state() helper of the unit tests.
add_executable(macros_bench macros.cc ${PROJECT_SOURCE_DIR}/tests/helper.cc)

target_include_directories(macros_bench
    PRIVATE
    ${PROJECT_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/bbdo
    ${CMAKE_BINARY_DIR})

target_precompile_headers(macros_bench REUSE_FROM cce_core)

target_link_libraries(macros_bench
    PRIVATE
    benchmark::benchmark
    -Wl,-whole-archive
    cce_core
    log_v2
    opentelemetry
    centreon_file_system
    ctncrypto
    Boost::program_options
    -Wl,-no-whole-archive
    enginerpc
    cerpc
    centreon_pb_bbdo
    centagent_lib
    centreon_process
    centreon_hexdump
    centreon_grpc
    centreon_http
    gRPC::grpc++
    protobuf::libprotobuf
    fmt::fmt
    ryml::ryml
    stdc++fs
    crypto
    ssl
    z
    pthread
    dl)
