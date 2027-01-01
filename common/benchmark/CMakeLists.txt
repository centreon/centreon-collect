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

find_package(benchmark CONFIG REQUIRED)

# Timeperiod computations as each consumer calls them: Engine and BAM
# (common/timeperiods), the agent (common/timeperiod_utils).
add_executable(timeperiods_bench timeperiods_bench.cc)

target_include_directories(timeperiods_bench PRIVATE ${CMAKE_SOURCE_DIR}
                                                     ${CMAKE_BINARY_DIR})

add_dependencies(timeperiods_bench target_timeperiod_proto)

target_link_libraries(
  timeperiods_bench
  PRIVATE benchmark::benchmark
          timeperiods
          centreon_engine_conf
          centreon_file_system
          OpenSSL::Crypto
          centreon_common_timeperiod
          log_v2
          protobuf::libprotobuf
          absl::strings
          spdlog::spdlog
          fmt::fmt)

# Does parse_perfdata() cost more than linearly in the number of metrics? The
# source is compiled in rather than linked from centreon_common, which would
# drag protobuf and log_v2 in for one function.
add_executable(common_perfdata_bench perfdata.cc ../src/perfdata.cc)
target_compile_features(common_perfdata_bench PRIVATE cxx_std_17)
target_compile_options(common_perfdata_bench PRIVATE -O2)
target_include_directories(common_perfdata_bench PRIVATE
    ${CMAKE_SOURCE_DIR}/common/inc
    ${CMAKE_SOURCE_DIR}/common/inc/com/centreon/common)
target_link_libraries(common_perfdata_bench
    PRIVATE
    benchmark::benchmark
    absl::flat_hash_set
    absl::strings
    spdlog::spdlog
    fmt::fmt)
