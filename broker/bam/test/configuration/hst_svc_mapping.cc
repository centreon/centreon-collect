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

#include "com/centreon/broker/bam/hst_svc_mapping.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker;
using com::centreon::common::log_v2::log_v2;

// Given an empty mapping
// Then a service is considered as activated
TEST(BamHstSvcMapping, UnknownServiceIsActivated) {
  bam::hst_svc_mapping mapping(log_v2::instance().get(log_v2::BAM));
  ASSERT_TRUE(mapping.get_activated(1, 2));
}

// Given a mapping where the activation of the service (1, 2) is set by ids
// Then only this service is changed
// And the activation can be set again
TEST(BamHstSvcMapping, SetActivated) {
  bam::hst_svc_mapping mapping(log_v2::instance().get(log_v2::BAM));
  mapping.set_activated(1, 2, false);
  ASSERT_FALSE(mapping.get_activated(1, 2));
  ASSERT_TRUE(mapping.get_activated(2, 2));
  ASSERT_TRUE(mapping.get_activated(1, 3));
  mapping.set_activated(1, 2, true);
  ASSERT_TRUE(mapping.get_activated(1, 2));
}

// Given a mapping where a service is known by its name
// When its activation is set by ids
// Then its name is still resolved
TEST(BamHstSvcMapping, SetActivatedKeepsTheName) {
  bam::hst_svc_mapping mapping(log_v2::instance().get(log_v2::BAM));
  mapping.set_service("host", "service", 1, 2, true);
  mapping.set_activated(1, 2, false);
  ASSERT_FALSE(mapping.get_activated(1, 2));
  ASSERT_EQ(mapping.get_service_id("host", "service"), std::make_pair(1u, 2u));
}
