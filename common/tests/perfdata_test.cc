/**
 * Copyright 2011 - 2019 Centreon (https://www.centreon.com/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * For more information : contact@centreon.com
 *
 */

#include <absl/strings/numbers.h>
#include <fmt/format.h>
#include <gtest/gtest.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <cmath>
#include <string_view>

#include "perfdata.hh"

using namespace com::centreon;
using namespace com::centreon::common;

/**
 *  Check that the perfdata assignment operator works properly.
 */
TEST(PerfData, Assign) {
  // First object.
  perfdata p1;
  p1.critical(42.0);
  p1.critical_low(-456.032);
  p1.critical_mode(false);
  p1.max(76.3);
  p1.min(567.2);
  p1.name("foo");
  p1.unit("bar");
  p1.value(52189.912);
  p1.value_type(perfdata::counter);
  p1.warning(4548.0);
  p1.warning_low(42.42);
  p1.warning_mode(true);

  // Second object.
  perfdata p2;
  p2.critical(2345678.9672374);
  p2.critical_low(-3284523786.8923);
  p2.critical_mode(true);
  p2.max(834857.9023);
  p2.min(348.239479);
  p2.name("merethis");
  p2.unit("centreon");
  p2.value(8374598345.234);
  p2.value_type(perfdata::absolute);
  p2.warning(0.823745784);
  p2.warning_low(NAN);
  p2.warning_mode(false);

  // Assignment.
  p2 = p1;

  // Change first object.
  p1.critical(9432.5);
  p1.critical_low(1000.0001);
  p1.critical_mode(true);
  p1.max(123.0);
  p1.min(843.876);
  p1.name("baz");
  p1.unit("qux");
  p1.value(3485.9);
  p1.value_type(perfdata::derive);
  p1.warning(3612.0);
  p1.warning_low(-987579.0);
  p1.warning_mode(false);

  // Check objects properties values.
  ASSERT_FALSE(fabs(p1.critical() - 9432.5f) > 0.00001f);
  ASSERT_TRUE(fabs(p1.critical_low() - 1000.0001f) < 0.0001f);
  ASSERT_FALSE(!p1.critical_mode());
  ASSERT_FALSE(fabs(p1.max() - 123.0f) > 0.00001f);
  ASSERT_TRUE(fabs(p1.min() - 843.876f) < 0.0001f);
  ASSERT_FALSE(p1.name() != "baz");
  ASSERT_FALSE(p1.unit() != "qux");
  ASSERT_TRUE(fabs(p1.value() - 3485.9f) < 0.0001f);
  ASSERT_FALSE(p1.value_type() != perfdata::derive);
  ASSERT_FALSE(fabs(p1.warning() - 3612.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p1.warning_low() + 987579.0f) > 0.01f);
  ASSERT_FALSE(p1.warning_mode());
  ASSERT_FALSE(fabs(p2.critical() - 42.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.critical_low() + 456.032f) > 0.00001f);
  ASSERT_FALSE(p2.critical_mode());
  ASSERT_FALSE(fabs(p2.max() - 76.3f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.min() - 567.2f) > 0.00001f);
  ASSERT_FALSE(p2.name() != "foo");
  ASSERT_FALSE(p2.unit() != "bar");
  ASSERT_FALSE(fabs(p2.value() - 52189.912f) > 0.00001f);
  ASSERT_FALSE(p2.value_type() != perfdata::counter);
  ASSERT_FALSE(fabs(p2.warning() - 4548.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.warning_low() - 42.42f) > 0.00001f);
  ASSERT_FALSE(!p2.warning_mode());
}

/**
 *  Check that the perfdata copy constructor works properly.
 */
TEST(PerfData, CopyCtor) {
  // First object.
  perfdata p1;
  p1.critical(42.0);
  p1.critical_low(-456.032);
  p1.critical_mode(false);
  p1.max(76.3);
  p1.min(567.2);
  p1.name("foo");
  p1.unit("bar");
  p1.value(52189.912);
  p1.value_type(perfdata::counter);
  p1.warning(4548.0);
  p1.warning_low(42.42);
  p1.warning_mode(true);

  // Second object.
  perfdata p2(p1);

  // Change first object.
  p1.critical(9432.5);
  p1.critical_low(1000.0001);
  p1.critical_mode(true);
  p1.max(123.0);
  p1.min(843.876);
  p1.name("baz");
  p1.unit("qux");
  p1.value(3485.9);
  p1.value_type(perfdata::derive);
  p1.warning(3612.0);
  p1.warning_low(-987579.0);
  p1.warning_mode(false);

  // Check objects properties values.
  ASSERT_FALSE(fabs(p1.critical() - 9432.5f) > 0.00001f);
  ASSERT_FALSE(fabs(p1.critical_low() - 1000.0001f) > 0.00001f);
  ASSERT_FALSE(!p1.critical_mode());
  ASSERT_FALSE(fabs(p1.max() - 123.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p1.min() - 843.876f) > 0.00001f);
  ASSERT_FALSE(p1.name() != "baz");
  ASSERT_FALSE(p1.unit() != "qux");
  ASSERT_FALSE(fabs(p1.value() - 3485.9f) > 0.00001f);
  ASSERT_FALSE(p1.value_type() != perfdata::derive);
  ASSERT_FALSE(fabs(p1.warning() - 3612.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p1.warning_low() + 987579.0f) > 0.01f);
  ASSERT_FALSE(p1.warning_mode());
  ASSERT_FALSE(fabs(p2.critical() - 42.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.critical_low() + 456.032f) > 0.00001f);
  ASSERT_FALSE(p2.critical_mode());
  ASSERT_FALSE(fabs(p2.max() - 76.3f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.min() - 567.2f) > 0.00001f);
  ASSERT_FALSE(p2.name() != "foo");
  ASSERT_FALSE(p2.unit() != "bar");
  ASSERT_FALSE(fabs(p2.value() - 52189.912f) > 0.00001f);
  ASSERT_FALSE(p2.value_type() != perfdata::counter);
  ASSERT_FALSE(fabs(p2.warning() - 4548.0f) > 0.00001f);
  ASSERT_FALSE(fabs(p2.warning_low() - 42.42f) > 0.00001f);
  ASSERT_FALSE(!p2.warning_mode());
}

/**
 *  Check that the perfdata object properly default constructs.
 *
 *  @return 0 on success.
 */
TEST(PerfData, DefaultCtor) {
  // Build object.
  perfdata p;

  // Check properties values.
  ASSERT_FALSE(!std::isnan(p.critical()));
  ASSERT_FALSE(!std::isnan(p.critical_low()));
  ASSERT_FALSE(p.critical_mode());
  ASSERT_FALSE(!std::isnan(p.max()));
  ASSERT_FALSE(!std::isnan(p.min()));
  ASSERT_FALSE(!p.name().empty());
  ASSERT_FALSE(!p.unit().empty());
  ASSERT_FALSE(!std::isnan(p.value()));
  ASSERT_FALSE(p.value_type() != perfdata::gauge);
  ASSERT_FALSE(!std::isnan(p.warning()));
  ASSERT_FALSE(!std::isnan(p.warning_low()));
  ASSERT_FALSE(p.warning_mode());
}

class PerfdataParser : public testing::Test {
 protected:
  static std::shared_ptr<spdlog::logger> _logger;
};

std::shared_ptr<spdlog::logger> PerfdataParser::_logger =
    spdlog::stdout_color_mt("perfdata_test");

// Given a misc::parser object
// When parse_perfdata() is called with a valid perfdata string
// Then perfdata are returned in a list
TEST_F(PerfdataParser, Simple1) {
  // Parse perfdata.
  std::vector<common::perfdata> lst{common::perfdata::parse_perfdata(
      0, 0, "time=2.45698s;2.000000;5.000000;0.000000;10.000000", _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 1u);
  std::vector<perfdata>::const_iterator it(lst.begin());
  perfdata expected;
  expected.name("time");
  expected.value_type(perfdata::gauge);
  expected.value(2.45698);
  expected.unit("s");
  expected.warning(2.0);
  expected.warning_low(0.0);
  expected.critical(5.0);
  expected.critical_low(0.0);
  expected.min(0.0);
  expected.max(10.0);
  ASSERT_TRUE(expected == *it);
}

TEST_F(PerfdataParser, Simple2) {
  // Parse perfdata.
  std::vector<common::perfdata> list{common::perfdata::parse_perfdata(
      0, 0, "'ABCD12E'=18.00%;15:;10:;0;100", _logger)};

  // Assertions.
  ASSERT_EQ(list.size(), 1u);
  std::vector<perfdata>::const_iterator it(list.begin());
  perfdata expected;
  expected.name("ABCD12E");
  expected.value_type(perfdata::gauge);
  expected.value(18.0);
  expected.unit("%");
  expected.warning(std::numeric_limits<double>::infinity());
  expected.warning_low(15.0);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(10.0);
  expected.min(0.0);
  expected.max(100.0);
  ASSERT_TRUE(expected == *it);
}

TEST_F(PerfdataParser, SeveralIdenticalMetrics) {
  // Parse perfdata.
  std::vector<common::perfdata> list{common::perfdata::parse_perfdata(
      0, 0, "'et'=18.00%;15:;10:;0;100 other=15 et=13.00%", _logger)};

  // Assertions.
  ASSERT_EQ(list.size(), 2u);
  std::vector<perfdata>::const_iterator it = list.begin();
  perfdata expected;
  expected.name("et");
  expected.value_type(perfdata::gauge);
  expected.value(18.0);
  expected.unit("%");
  expected.warning(std::numeric_limits<double>::infinity());
  expected.warning_low(15.0);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(10.0);
  expected.min(0.0);
  expected.max(100.0);
  ASSERT_TRUE(expected == *it);
  ++it;
  ASSERT_EQ(it->name(), std::string_view("other"));
  ASSERT_EQ(it->value(), 15);
  ASSERT_EQ(it->value_type(), perfdata::gauge);
}

TEST_F(PerfdataParser, ComplexSeveralIdenticalMetrics) {
  // Parse perfdata.
  std::vector<common::perfdata> list{common::perfdata::parse_perfdata(
      0, 0, "'d[foo]'=18.00%;15:;10:;0;100 other=15 a[foo]=13.00%", _logger)};

  // Assertions.
  ASSERT_EQ(list.size(), 2u);
  std::vector<perfdata>::const_iterator it = list.begin();
  perfdata expected;
  expected.name("foo");
  expected.value_type(perfdata::derive);
  expected.value(18.0);
  expected.unit("%");
  expected.warning(std::numeric_limits<double>::infinity());
  expected.warning_low(15.0);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(10.0);
  expected.min(0.0);
  expected.max(100.0);
  ASSERT_TRUE(expected == *it);
  ++it;
  ASSERT_EQ(it->name(), std::string_view("other"));
  ASSERT_EQ(it->value(), 15);
  ASSERT_EQ(it->value_type(), perfdata::gauge);
}

TEST_F(PerfdataParser, Complex1) {
  // Parse perfdata.
  std::vector<perfdata> list{perfdata::parse_perfdata(
      0, 0,
      "time=2.45698s;;nan;;inf d[metric]=239765B/s;5;;-inf; "
      "infotraffic=18x;;;; a[foo]=1234;10;11: c[bar]=1234;~:10;20:30 "
      "baz=1234;@10:20; 'q u x'=9queries_per_second;@10:;@5:;0;100",
      _logger)};

  // Assertions.
  ASSERT_EQ(list.size(), 7u);
  std::vector<perfdata>::const_iterator it(list.begin());
  perfdata expected;

  // #1.
  expected.name("time");
  expected.value_type(perfdata::gauge);
  expected.value(2.45698);
  expected.unit("s");
  expected.max(std::numeric_limits<double>::infinity());
  ASSERT_TRUE(expected == *it);
  ++it;

  // #2.
  expected = perfdata();
  expected.name("metric");
  expected.value_type(perfdata::derive);
  expected.value(239765);
  expected.unit("B/s");
  expected.warning(5.0);
  expected.warning_low(0.0);
  expected.min(-std::numeric_limits<double>::infinity());
  ASSERT_TRUE(expected == *it);
  ++it;

  // #3.
  expected = perfdata();
  expected.name("infotraffic");
  expected.value_type(perfdata::gauge);
  expected.value(18.0);
  expected.unit("x");
  ASSERT_TRUE(expected == *it);
  ++it;

  // #4.
  expected = perfdata();
  expected.name("foo");
  expected.value_type(perfdata::absolute);
  expected.value(1234.0);
  expected.warning(10.0);
  expected.warning_low(0.0);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(11.0);
  ASSERT_TRUE(expected == *it);
  ++it;

  // #5.
  expected = perfdata();
  expected.name("bar");
  expected.value_type(perfdata::counter);
  expected.value(1234.0);
  expected.warning(10.0);
  expected.warning_low(-std::numeric_limits<double>::infinity());
  expected.critical(30.0);
  expected.critical_low(20.0);
  ASSERT_TRUE(expected == *it);
  ++it;

  // #6.
  expected = perfdata();
  expected.name("baz");
  expected.value_type(perfdata::gauge);
  expected.value(1234.0);
  expected.warning(20.0);
  expected.warning_low(10.0);
  expected.warning_mode(true);
  ASSERT_TRUE(expected == *it);
  ++it;

  // #7.
  expected = perfdata();
  expected.name("q u x");
  expected.value_type(perfdata::gauge);
  expected.value(9.0);
  expected.unit("queries_per_second");
  expected.warning(std::numeric_limits<double>::infinity());
  expected.warning_low(10.0);
  expected.warning_mode(true);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(5.0);
  expected.critical_mode(true);
  expected.min(0.0);
  expected.max(100.0);
  ASSERT_TRUE(expected == *it);
}

// Given a misc::parser object
// When parse_perfdata() is called multiple time with valid strings
// Then the corresponding perfdata list is returned
TEST_F(PerfdataParser, Loop) {
  // Objects.
  std::vector<perfdata> list;

  // Loop.
  for (uint32_t i(0); i < 10000; ++i) {
    // Parse perfdata string.
    list = common::perfdata::parse_perfdata(
        0, 0, "c[time]=2.45698s;2.000000;5.000000;0.000000;10.000000", _logger);

    // Assertions.
    ASSERT_EQ(list.size(), 1u);
    std::vector<perfdata>::const_iterator it(list.begin());
    perfdata expected;
    expected.name("time");
    expected.value_type(perfdata::counter);
    expected.value(2.45698);
    expected.unit("s");
    expected.warning(2.0);
    expected.warning_low(0.0);
    expected.critical(5.0);
    expected.critical_low(0.0);
    expected.min(0.0);
    expected.max(10.0);
    ASSERT_TRUE(expected == *it);
    ++it;
  }
}

// Given a misc::parser object
// When parse_perfdata() is called with an invalid string
TEST_F(PerfdataParser, Incorrect1) {
  // Attempt to parse perfdata.
  auto list{common::perfdata::parse_perfdata(0, 0, "metric1= 10 metric2=42",
                                             _logger)};
  ASSERT_EQ(list.size(), 1u);
  ASSERT_EQ(list.back().name(), "metric2");
  ASSERT_EQ(list.back().value(), 42);
}

// Given a misc::parser object
// When parse_perfdata() is called with a metric without value but with unit
TEST_F(PerfdataParser, Incorrect2) {
  // Then
  auto list{common::perfdata::parse_perfdata(0, 0, "metric=kb/s", _logger)};
  ASSERT_TRUE(list.empty());
}

TEST_F(PerfdataParser, LabelWithSpaces) {
  // Parse perfdata.
  auto lst{common::perfdata::parse_perfdata(0, 0, "  'foo  bar   '=2s;2;5;;",
                                            _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 1u);
  std::vector<perfdata>::const_iterator it(lst.begin());
  perfdata expected;
  expected.name("foo  bar");
  expected.value_type(perfdata::gauge);
  expected.value(2);
  expected.unit("s");
  expected.warning(2.0);
  expected.warning_low(0.0);
  expected.critical(5.0);
  expected.critical_low(0.0);
  ASSERT_TRUE(expected == *it);
}

TEST_F(PerfdataParser, LabelWithSpacesMultiline) {
  // Parse perfdata.
  auto lst{common::perfdata::parse_perfdata(0, 0, "  'foo  bar   '=2s;2;5;;",
                                            _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 1u);
  std::vector<perfdata>::const_iterator it(lst.begin());
  perfdata expected;
  expected.name("foo  bar");
  expected.value_type(perfdata::gauge);
  expected.value(2);
  expected.unit("s");
  expected.warning(2.0);
  expected.warning_low(0.0);
  expected.critical(5.0);
  expected.critical_low(0.0);
  ASSERT_TRUE(expected == *it);
}

TEST_F(PerfdataParser, Complex2) {
  // Parse perfdata.
  auto list{perfdata::parse_perfdata(
      0, 0,
      "'  \n time'=2,45698s;;nan;;inf d[metric]=239765B/s;5;;-inf; "
      "g[test]=8x;;;;"
      " infotraffic=18,6x;;;; a[foo]=1234,17;10;11: "
      "c[bar]=1234,147;~:10;20:30",
      _logger)};

  // Assertions.
  ASSERT_EQ(list.size(), 6u);
  std::vector<perfdata>::const_iterator it(list.begin());
  perfdata expected;

  // #1.
  expected.name("time");
  expected.value_type(perfdata::gauge);
  expected.value(2.45698);
  expected.unit("s");
  expected.max(std::numeric_limits<double>::infinity());
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;

  // #2.
  expected = perfdata();
  expected.name("metric");
  expected.value_type(perfdata::derive);
  expected.value(239765);
  expected.unit("B/s");
  expected.warning(5.0);
  expected.warning_low(0.0);
  expected.min(-std::numeric_limits<double>::infinity());
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;

  // #3.
  expected = perfdata();
  expected.name("test");
  expected.value_type(perfdata::gauge);
  expected.value(8);
  expected.unit("x");
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;

  // #4.
  expected = perfdata();
  expected.name("infotraffic");
  expected.value_type(perfdata::gauge);
  expected.value(18.6);
  expected.unit("x");
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;

  // #5.
  expected = perfdata();
  expected.name("foo");
  expected.value_type(perfdata::absolute);
  expected.value(1234.17);
  expected.warning(10.0);
  expected.warning_low(0.0);
  expected.critical(std::numeric_limits<double>::infinity());
  expected.critical_low(11.0);
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;

  // #6.
  expected = perfdata();
  expected.name("bar");
  expected.value_type(perfdata::counter);
  expected.value(1234.147);
  expected.warning(10.0);
  expected.warning_low(-std::numeric_limits<double>::infinity());
  expected.critical(30.0);
  expected.critical_low(20.0);
  ASSERT_TRUE(expected == *it);
  ASSERT_FALSE(expected != *it);
  ++it;
}

// Given a misc::parser object
// When parse_perfdata() is called with a valid perfdata string
// Then perfdata are returned in a list
TEST_F(PerfdataParser, SimpleWithR) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "'total'=5;;;0;\r", _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 1u);
  std::vector<perfdata>::const_iterator it(lst.begin());
  perfdata expected;
  expected.name("total");
  expected.value_type(perfdata::gauge);
  expected.value(5);
  expected.unit("");
  expected.warning(NAN);
  expected.warning_low(NAN);
  expected.critical(NAN);
  expected.critical_low(NAN);
  expected.min(0.0);
  expected.max(NAN);
  ASSERT_TRUE(expected == *it);
}

// Given a misc::parser object
// When parse_perfdata() is called with a valid perfdata string
// Then perfdata are returned in a list
TEST_F(PerfdataParser, BadMetric) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "user1=1 user2=2 =1 user3=3",
                                            _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 3u);
  int i = 1;
  for (auto& p : lst) {
    ASSERT_EQ(p.name(), fmt::format("user{}", i));
    ASSERT_EQ(p.value(), static_cast<double>(i));
    ++i;
  }
}

TEST_F(PerfdataParser, BadMetric1) {
  auto lst{common::perfdata::parse_perfdata(
      0, 0, "user1=1 user2=2 user4= user3=3", _logger)};

  // Assertions.
  ASSERT_EQ(lst.size(), 3u);
  int i = 1;
  for (auto& p : lst) {
    ASSERT_EQ(p.name(), fmt::format("user{}", i));
    ASSERT_EQ(p.value(), static_cast<double>(i));
    ++i;
  }
}

TEST_F(PerfdataParser, ExtractPerfdataBrackets) {
  std::string perfdata(
      "'xx[aa a aa]'=2;3;7;1;9 '[a aa]'=12;25;50;0;118 'aa a]'=28;13;54;0;80");
  auto lst{common::perfdata::parse_perfdata(0, 0, perfdata, _logger)};
  auto it = lst.begin();
  ASSERT_NE(it, lst.end());
  ASSERT_EQ(it->name(), "xx[aa a aa]");
  ++it;
  ASSERT_NE(it, lst.end());
  ASSERT_EQ(it->name(), "[a aa]");
  ++it;
  ASSERT_NE(it, lst.end());
  ASSERT_EQ(it->name(), "aa a]");
}

/*
 * Given a quoted label containing quotes escaped by doubling them, spaces and
 * equal signs (an X.509 subject)
 * Then the label is unquoted and unescaped
 */
TEST_F(PerfdataParser, QuotedLabelWithEscapedQuote) {
  auto lst{common::perfdata::parse_perfdata(
      0, 0, "'C=FR, S=Côte-d''Or#cert.expires'=123s;;;0; 'it''s'=1 plain=2",
      _logger)};
  ASSERT_EQ(lst.size(), 3u);
  auto it = lst.begin();
  ASSERT_EQ(it->name(), "C=FR, S=Côte-d'Or#cert.expires");
  ASSERT_EQ(it->value(), 123);
  ASSERT_EQ(it->unit(), "s");
  ++it;
  ASSERT_EQ(it->name(), "it's");
  ASSERT_EQ(it->value(), 1);
  ++it;
  ASSERT_EQ(it->name(), "plain");
  ASSERT_EQ(it->value(), 2);
}

// The type prefixes are lowercase, and only when the name ends with ']'. This
// is deliberate rather than an oversight: widening it to uppercase would rename
// every metric a plugin emits as "C[foo]" from "C[foo]" to "foo", which is a
// grammar change and not a bug fix. The test exists so that the decision is not
// undone by accident.
TEST_F(PerfdataParser, TypePrefixIsCaseSensitive) {
  /* Four distinct labels on purpose: two metrics ending up with the same name
   * would trip the duplicate detection and one of them would be dropped, which
   * is not what this test is about. */
  auto lst{common::perfdata::parse_perfdata(
      0, 0, "g[one]=1 G[two]=2 c[three]=3 C[four]=4", _logger)};
  ASSERT_EQ(lst.size(), 4u);
  auto it = lst.begin();
  ASSERT_EQ(it->name(), "one");
  ASSERT_EQ(it->value_type(), common::perfdata::gauge);
  ++it;
  ASSERT_EQ(it->name(), "G[two]");
  ASSERT_EQ(it->value_type(), common::perfdata::gauge);
  ++it;
  ASSERT_EQ(it->name(), "three");
  ASSERT_EQ(it->value_type(), common::perfdata::counter);
  ++it;
  ASSERT_EQ(it->name(), "C[four]");
  ASSERT_EQ(it->value_type(), common::perfdata::gauge);
}

// A type prefix with nothing inside leaves no name at all, and a metric without
// a name is dropped. The one that follows is still read.
TEST_F(PerfdataParser, TypePrefixWithEmptyLabel) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "g[]=1 kept=2", _logger)};
  ASSERT_EQ(lst.size(), 1u);
  ASSERT_EQ(lst.back().name(), "kept");
  ASSERT_EQ(lst.back().value(), 2);
}

// Six fields is all the grammar defines. Anything after the sixth is ignored
// rather than read as the beginning of another metric.
TEST_F(PerfdataParser, MoreFieldsThanTheGrammarDefines) {
  auto lst{
      common::perfdata::parse_perfdata(0, 0, "a=1;2;3;4;5;6;7 b=8", _logger)};
  ASSERT_EQ(lst.size(), 2u);
  auto it = lst.begin();
  ASSERT_EQ(it->name(), "a");
  ASSERT_EQ(it->value(), 1);
  ASSERT_EQ(it->warning(), 2);
  ASSERT_EQ(it->critical(), 3);
  ASSERT_EQ(it->min(), 4);
  ASSERT_EQ(it->max(), 5);
  ++it;
  ASSERT_EQ(it->name(), "b");
  ASSERT_EQ(it->value(), 8);
}

// An exponent belongs to the number when it is complete, and is the unit when
// it is not: "12e" is twelve, in a unit called "e".
TEST_F(PerfdataParser, Exponent) {
  auto lst{common::perfdata::parse_perfdata(
      0, 0, "full=12e5 negative=3E-2 truncated=12e signed=1.5e+3", _logger)};
  ASSERT_EQ(lst.size(), 4u);
  auto it = lst.begin();
  ASSERT_EQ(it->value(), 1200000);
  ASSERT_EQ(it->unit(), "");
  ++it;
  ASSERT_FLOAT_EQ(it->value(), 0.03);
  ASSERT_EQ(it->unit(), "");
  ++it;
  ASSERT_EQ(it->value(), 12);
  ASSERT_EQ(it->unit(), "e");
  ++it;
  ASSERT_FLOAT_EQ(it->value(), 1500);
  ASSERT_EQ(it->unit(), "");
}

// The parser takes a view and must stop at its end, even when valid perf data
// follows in the buffer: that is the whole contract of the std::string_view
// signature, which a NUL-terminated string would not exercise.
TEST_F(PerfdataParser, StopsAtTheEndOfTheView) {
  const std::string buffer{"a=1 b=2"};
  auto lst{common::perfdata::parse_perfdata(
      0, 0, std::string_view(buffer).substr(0, 3), _logger)};
  ASSERT_EQ(lst.size(), 1u);
  ASSERT_EQ(lst.front().name(), "a");
  ASSERT_EQ(lst.front().value(), 1);
}

// Nothing to read gives nothing, without an error.
TEST_F(PerfdataParser, EmptyOrBlankOutput) {
  ASSERT_TRUE(common::perfdata::parse_perfdata(0, 0, "", _logger).empty());
  ASSERT_TRUE(
      common::perfdata::parse_perfdata(0, 0, " \t \r\n", _logger).empty());
}

// A unit repeated on every threshold, as some plugins write it, does not shift
// the fields: the thresholds, min and max are all read.
TEST_F(PerfdataParser, UnitRepeatedOnThresholds) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "time=0.5s;1s;2s;0s;10s",
                                            _logger)};
  ASSERT_EQ(lst.size(), 1u);
  const perfdata& p = lst.front();
  ASSERT_FLOAT_EQ(p.value(), 0.5);
  ASSERT_EQ(p.unit(), "s");
  ASSERT_EQ(p.warning(), 1);
  ASSERT_EQ(p.critical(), 2);
  ASSERT_EQ(p.min(), 0);
  ASSERT_EQ(p.max(), 10);
}

// '~' without ':' is a high bound of minus infinity, and the next field is the
// critical threshold, not the minimum.
TEST_F(PerfdataParser, TildeWithoutColon) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=1;~;5", _logger)};
  ASSERT_EQ(lst.size(), 1u);
  const perfdata& p = lst.front();
  ASSERT_TRUE(std::isinf(p.warning()) && p.warning() < 0);
  ASSERT_EQ(p.critical(), 5);
  ASSERT_TRUE(std::isnan(p.min()));
}

// A critical threshold starting with ':' belongs to the critical field, whether
// the warning one is set or empty: it is not the high bound of the warning.
TEST_F(PerfdataParser, CriticalStartingWithColon) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=1;2;:5;0;10 b=1;;:5;0;10",
                                            _logger)};
  ASSERT_EQ(lst.size(), 2u);
  ASSERT_EQ(lst[0].warning_low(), 0);
  ASSERT_EQ(lst[0].warning(), 2);
  ASSERT_TRUE(std::isnan(lst[1].warning_low()));
  ASSERT_TRUE(std::isnan(lst[1].warning()));
  for (const perfdata& p : lst) {
    ASSERT_EQ(p.critical(), 5) << p.name();
    ASSERT_EQ(p.min(), 0) << p.name();
    ASSERT_EQ(p.max(), 10) << p.name();
  }
}

// A separator alone is not a number: as a threshold it is no threshold, and
// after a ':' it leaves the high bound at plus infinity.
TEST_F(PerfdataParser, LoneSeparator) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=1;,;3 b=1;10:,", _logger)};
  ASSERT_EQ(lst.size(), 2u);
  ASSERT_TRUE(std::isnan(lst[0].warning()));
  ASSERT_EQ(lst[0].critical(), 3);
  ASSERT_EQ(lst[1].warning_low(), 10);
  ASSERT_TRUE(std::isinf(lst[1].warning()) && lst[1].warning() > 0);
}

// The sixth field and beyond are ignored even when they look like a metric:
// "b=7" here belongs to the fields of "a", separated by ';' and not by a blank.
TEST_F(PerfdataParser, MetricAfterTheSixthField) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=1;2;3;4;5;b=7", _logger)};
  ASSERT_EQ(lst.size(), 1u);
  ASSERT_EQ(lst.front().name(), "a");
  ASSERT_EQ(lst.front().max(), 5);
}

// Hexadecimal is not part of the grammar: "0x1F" is zero in a unit "x1F".
TEST_F(PerfdataParser, HexadecimalIsNotANumber) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=0x1F", _logger)};
  ASSERT_EQ(lst.size(), 1u);
  ASSERT_EQ(lst.front().value(), 0);
  ASSERT_EQ(lst.front().unit(), "x1F");
}

// A quote that is never closed swallows the rest of the output into the name,
// which then has no '=' after it: nothing is read.
TEST_F(PerfdataParser, UnterminatedQuote) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "'abc=1 b=2", _logger)};
  ASSERT_TRUE(lst.empty());
}

// Bytes above 127 are kept as they are in a label.
TEST_F(PerfdataParser, NonAsciiLabel) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "'débit réseau'=3 été=4",
                                            _logger)};
  ASSERT_EQ(lst.size(), 2u);
  ASSERT_EQ(lst[0].name(), "débit réseau");
  ASSERT_EQ(lst[0].value(), 3);
  ASSERT_EQ(lst[1].name(), "été");
  ASSERT_EQ(lst[1].value(), 4);
}

// The forms of number strtof accepted: explicit sign, no integer part, no
// fractional part, decimal comma without integer part. A lone comma is no
// number, and its metric is dropped.
TEST_F(PerfdataParser, NumberForms) {
  auto lst{common::perfdata::parse_perfdata(0, 0, "a=+5 b=.5 c=5. d=,5 e=,",
                                            _logger)};
  ASSERT_EQ(lst.size(), 4u);
  ASSERT_EQ(lst[0].value(), 5);
  ASSERT_FLOAT_EQ(lst[1].value(), 0.5);
  ASSERT_EQ(lst[2].value(), 5);
  ASSERT_FLOAT_EQ(lst[3].value(), 0.5);
}

// Numbers are computed by the parser itself when a float holds them exactly
// enough, and by abseil otherwise. Both ways must give the nearest float, so
// the comparison is exact, on each side of every limit between the two.
TEST_F(PerfdataParser, NumbersAreTheNearestFloat) {
  for (std::string_view number : {"0",
                                  "-0.0",
                                  "12.5",
                                  "-12.5",
                                  "0.1",
                                  "1.05",
                                  "0.001",
                                  "007.250",
                                  "16777216",
                                  "16777217",
                                  "1677721.6",
                                  "1677721.7",
                                  "1073741824.5",
                                  "4294967296",
                                  "0.0000000001",
                                  "0.00000000001",
                                  "9999999999999999999",
                                  "18446744073709551616",
                                  "123456789012345678901234567890",
                                  "1e3",
                                  "1.5e-3",
                                  "-2E+2"}) {
    float expected;
    ASSERT_TRUE(absl::SimpleAtof(number, &expected)) << number;
    auto lst{common::perfdata::parse_perfdata(
        0, 0, fmt::format("a={}MB", number), _logger)};
    ASSERT_EQ(lst.size(), 1u) << number;
    ASSERT_EQ(lst.front().value(), expected) << number;
    ASSERT_EQ(std::signbit(lst.front().value()), std::signbit(expected))
        << number;
    ASSERT_EQ(lst.front().unit(), "MB") << number;
  }
}

// An exponent without digits belongs to the unit.
TEST_F(PerfdataParser, IncompleteExponentIsAUnit) {
  auto lst{
      common::perfdata::parse_perfdata(0, 0, "a=12e b=12e+ c=1,5e2x", _logger)};
  ASSERT_EQ(lst.size(), 3u);
  ASSERT_EQ(lst[0].value(), 12);
  ASSERT_EQ(lst[0].unit(), "e");
  ASSERT_EQ(lst[1].value(), 12);
  ASSERT_EQ(lst[1].unit(), "e+");
  ASSERT_EQ(lst[2].value(), 150);
  ASSERT_EQ(lst[2].unit(), "x");
}
