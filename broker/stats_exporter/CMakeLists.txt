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

# Global options.
set(INC_DIR
    "${PROJECT_SOURCE_DIR}/stats_exporter/inc/com/centreon/broker/stats_exporter"
)
set(SRC_DIR "${PROJECT_SOURCE_DIR}/stats_exporter/src")
set(TEST_DIR "${PROJECT_SOURCE_DIR}/stats_exporter/test")

# The gRPC exporter comes from the otlp module (static library otlp_transport).
include_directories(inc
  ${PROJECT_SOURCE_DIR}/otlp/inc
  ${PROJECT_SOURCE_DIR}/neb/inc
  ${CMAKE_SOURCE_DIR}/common/grpc/inc
)

# Sources.
set(SOURCES
  ${SRC_DIR}/broker_source.cc
  ${SRC_DIR}/connector.cc
  ${SRC_DIR}/factory.cc
  ${SRC_DIR}/main.cc
  ${SRC_DIR}/metrics_builder.cc
  ${SRC_DIR}/poller_registry.cc
  ${SRC_DIR}/stream.cc
)

# Headers.
set(HEADERS
  ${INC_DIR}/broker_source.hh
  ${INC_DIR}/connector.hh
  ${INC_DIR}/exporter_config.hh
  ${INC_DIR}/factory.hh
  ${INC_DIR}/metrics_builder.hh
  ${INC_DIR}/poller_registry.hh
  ${INC_DIR}/stream.hh
)

# Stats exporter module.
set(STATS_EXPORTER "15-stats_exporter")
set(STATS_EXPORTER "${STATS_EXPORTER}" PARENT_SCOPE)
add_library("${STATS_EXPORTER}" SHARED
  ${SOURCES}
  ${HEADERS}
)
set_target_properties("${STATS_EXPORTER}" PROPERTIES PREFIX ""
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/broker/lib")

add_dependencies("${STATS_EXPORTER}" otlp_transport pb_neb_lib)

target_link_libraries("${STATS_EXPORTER}"
  otlp_transport
  pb_otel_grpc_lib
  pb_open_telemetry_lib
  centreon_grpc
  centreon_common
  pb_neb_lib centreon_pb_bbdo fmt::fmt)

target_precompile_headers(${STATS_EXPORTER} PRIVATE precomp_inc/precomp.hpp)

# Testing.
if(WITH_TESTING)
  set(
    TESTS_SOURCES
    ${TESTS_SOURCES}
    ${TEST_DIR}/broker_source_test.cc
    ${TEST_DIR}/factory_test.cc
    ${TEST_DIR}/metrics_builder_test.cc
    ${TEST_DIR}/poller_registry_test.cc
    ${TEST_DIR}/stream_test.cc
    PARENT_SCOPE
  )
  set(
    TESTS_LIBRARIES
    ${TESTS_LIBRARIES}
    ${STATS_EXPORTER}
    PARENT_SCOPE
  )
endif(WITH_TESTING)

# Install rule.
install(TARGETS "${STATS_EXPORTER}"
  LIBRARY DESTINATION "${PREFIX_MODULES}"
)
