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

#include "com/centreon/broker/bam/exp_parser.hh"

#include <gtest/gtest.h>

using namespace com::centreon::broker;

using services = absl::flat_hash_set<std::pair<std::string, std::string>>;

// Given an expression with the brace syntax on two services
// Then the two services are returned
TEST(BamExpParserGetNamedServices, BraceSyntax) {
  bam::exp_parser p(
      "{host_1 service_1} {IS} {OK} {AND} {host_2 service_2} {IS} {CRITICAL}");
  ASSERT_EQ(p.get_named_services(),
            (services{{"host_1", "service_1"}, {"host_2", "service_2"}}));
}

// Given an expression with the function SERVICESTATUS()
// Then its service is returned
TEST(BamExpParserGetNamedServices, FunctionSyntax) {
  bam::exp_parser p("SERVICESTATUS(host_1, service_1) IS OK");
  ASSERT_EQ(p.get_named_services(), (services{{"host_1", "service_1"}}));
}

// Given an expression that begins with an operator and nested parentheses
// Then the operators are not taken for names
TEST(BamExpParserGetNamedServices, NestedExpression) {
  bam::exp_parser p(
      "NOT (SERVICESTATUS(host_1, service_1) IS OK OR "
      "(SERVICESTATUS(host_2, service_2) IS WARNING))");
  ASSERT_EQ(p.get_named_services(),
            (services{{"host_1", "service_1"}, {"host_2", "service_2"}}));
}

// Given an expression that names the same service twice
// Then the service is returned once
TEST(BamExpParserGetNamedServices, SameServiceTwice) {
  bam::exp_parser p(
      "{host_1 service_1} {IS} {OK} {OR} {host_1 service_1} {IS} {WARNING}");
  ASSERT_EQ(p.get_named_services(), (services{{"host_1", "service_1"}}));
}

// Given a service whose name contains spaces and non ASCII characters
// Then its full name is returned
TEST(BamExpParserGetNamedServices, NameWithSpaces) {
  bam::exp_parser p("{host_1 État du disque} {IS} {OK}");
  ASSERT_EQ(p.get_named_services(), (services{{"host_1", "État du disque"}}));
}

// Given expressions without any service
// Then nothing is returned
TEST(BamExpParserGetNamedServices, NoService) {
  ASSERT_TRUE(bam::exp_parser("").get_named_services().empty());
  ASSERT_TRUE(bam::exp_parser("1 + 2 > 3").get_named_services().empty());
  ASSERT_TRUE(
      bam::exp_parser("{host_1} {IS} {UP}").get_named_services().empty());
}

// Given calls to SERVICESTATUS() without enough arguments
// Then nothing is returned
TEST(BamExpParserGetNamedServices, MissingArguments) {
  ASSERT_TRUE(bam::exp_parser("SERVICESTATUS()").get_named_services().empty());
  ASSERT_TRUE(
      bam::exp_parser("SERVICESTATUS(host_1)").get_named_services().empty());
}

// Given an expression with mismatched parentheses
// Then an exception is thrown
TEST(BamExpParserGetNamedServices, InvalidExpression) {
  bam::exp_parser p("(SERVICESTATUS(host_1, service_1) IS OK");
  ASSERT_THROW(p.get_named_services(), std::exception);
}

// Given a parser
// When the services are read between two calls to get_postfix()
// Then the postfix notation is the same
TEST(BamExpParserGetNamedServices, PostfixUnchanged) {
  bam::exp_parser p("SERVICESTATUS(host_1, service_1) IS OK");
  const bam::exp_parser::notation postfix = p.get_postfix();
  p.get_named_services();
  ASSERT_EQ(p.get_postfix(), postfix);
}
