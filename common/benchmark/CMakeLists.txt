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

# Timeperiod computations as each consumer calls them: Engine and the agent
# (common/timeperiod_utils), BAM (broker/core/src/time).
set(BROKER_TIME_DIR ${CMAKE_SOURCE_DIR}/broker/core/src/time)

add_executable(
  timeperiods_bench
  timeperiods_bench.cc
  ${BROKER_TIME_DIR}/daterange.cc
  ${BROKER_TIME_DIR}/timeperiod.cc
  ${BROKER_TIME_DIR}/timerange.cc
  ${BROKER_TIME_DIR}/timezone_locker.cc
  ${BROKER_TIME_DIR}/timezone_manager.cc)

target_include_directories(
  timeperiods_bench PRIVATE ${CMAKE_SOURCE_DIR}/broker/core/inc
                            ${CMAKE_SOURCE_DIR}/common/inc ${CMAKE_BINARY_DIR})

# The broker::time sources rely on the Broker precompiled header for their
# standard includes.
set_source_files_properties(
  ${BROKER_TIME_DIR}/daterange.cc ${BROKER_TIME_DIR}/timeperiod.cc
  ${BROKER_TIME_DIR}/timerange.cc ${BROKER_TIME_DIR}/timezone_locker.cc
  ${BROKER_TIME_DIR}/timezone_manager.cc
  PROPERTIES COMPILE_OPTIONS
             "-include;${CMAKE_SOURCE_DIR}/broker/core/precomp_inc/precomp.hpp")

add_dependencies(timeperiods_bench target_timeperiod_proto)

target_link_libraries(
  timeperiods_bench
  PRIVATE benchmark::benchmark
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
