/**
 * Copyright 2011-2013,2017-2021 Centreon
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

#include <absl/container/flat_hash_set.h>
#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <absl/strings/numbers.h>
#include <absl/strings/str_replace.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "perfdata.hh"

using namespace com::centreon::common;

/**
 *  Default constructor.
 */
perfdata::perfdata()
    : _critical(NAN),
      _critical_low(NAN),
      _critical_mode(false),
      _max(NAN),
      _min(NAN),
      _value(NAN),
      _value_type(gauge),
      _warning(NAN),
      _warning_low(NAN),
      _warning_mode(false) {}

/**
 *  Comparison helper.
 *
 *  @param[in] a First value.
 *  @param[in] b Second value.
 *
 *  @return true if a and b are equal.
 */
static inline bool float_equal(float a, float b) {
  return (std::isnan(a) && std::isnan(b)) ||
         (std::isinf(a) && std::isinf(b) &&
          std::signbit(a) == std::signbit(b)) ||
         (std::isfinite(a) && std::isfinite(b) &&
          fabs(a - b) <= 0.01 * fabs(a));
}

namespace com::centreon::common {
/**
 *  Compare two perfdata objects.
 *
 *  @param[in] left  First object.
 *  @param[in] right Second object.
 *
 *  @return true if both objects are equal.
 */
bool operator==(perfdata const& left, perfdata const& right) {
  return float_equal(left.critical(), right.critical()) &&
         float_equal(left.critical_low(), right.critical_low()) &&
         left.critical_mode() == right.critical_mode() &&
         float_equal(left.max(), right.max()) &&
         float_equal(left.min(), right.min()) && left.name() == right.name() &&
         left.unit() == right.unit() &&
         float_equal(left.value(), right.value()) &&
         left.value_type() == right.value_type() &&
         float_equal(left.warning(), right.warning()) &&
         float_equal(left.warning_low(), right.warning_low()) &&
         left.warning_mode() == right.warning_mode();
}

/**
 *  Compare two perfdata objects.
 *
 *  @param[in] left  First object.
 *  @param[in] right Second object.
 *
 *  @return true if both objects are inequal.
 */
bool operator!=(perfdata const& left, perfdata const& right) {
  return !(left == right);
}

/******************************************************************/
/************************* IPC FUNCTIONS **************************/
/******************************************************************/

/**
 * @brief Parse buffer and fill the three strings given as references:
 *    * short_output
 *    * long_output
 *    * perf_data
 *
 * @param[in] buffer
 * @param[out] short_output
 * @param[out] long_output
 * @param[out] perf_data
 * @param[in] escape_newlines_please To escape new lines in the returned strings
 * @param[in] newlines_are_escaped To consider input newlines as escaped.
 *
 */
void parse_check_output(std::string_view buffer,
                        std::string& short_buffer,
                        std::string& long_buffer,
                        std::string& pd_buffer,
                        bool escape_newlines_please,
                        bool newlines_are_escaped) {
  bool long_pipe{false};
  bool perfdata_already_filled{false};

  bool eof{false};
  /* pos_line is used to cut a line
   * start_line is the position of the line begin
   * end_line is the position of the line end. */
  size_t start_line{0}, end_line, pos_line;
  int line_number{1};
  while (!eof) {
    if (newlines_are_escaped &&
        (pos_line = buffer.find("\\n", start_line)) != std::string::npos) {
      end_line = pos_line;
      pos_line += 2;
    } else if ((pos_line = buffer.find("\n", start_line)) !=
               std::string::npos) {
      end_line = pos_line;
      pos_line++;
    } else {
      end_line = buffer.size();
      eof = true;
    }
    std::string_view line = buffer.substr(start_line, end_line - start_line);
    size_t pipe;
    if (!long_pipe)
      pipe = line.find_last_of('|');
    else
      pipe = std::string::npos;

    if (pipe != std::string::npos) {
      end_line = pipe;
      /* Let's trim the output */
      while (end_line > 1 && std::isspace(line[end_line - 1]))
        end_line--;

      /* Let's trim the output */
      pipe++;
      while (pipe < line.size() - 1 && std::isspace(line[pipe]))
        pipe++;

      if (line_number == 1) {
        short_buffer.append(line.substr(0, end_line));
        pd_buffer.append(line.substr(pipe));
        perfdata_already_filled = true;
      } else {
        if (line_number > 2)
          long_buffer.append(escape_newlines_please ? "\\n" : "\n");
        long_buffer.append(line.substr(0, end_line));
        if (perfdata_already_filled)
          pd_buffer.append(" ");
        pd_buffer.append(line.substr(pipe));
        // Now, all new lines contain perfdata.
        long_pipe = true;
      }
    } else {
      /* Let's trim the output */
      end_line = line.size();
      while (end_line > 1 && std::isspace(line[end_line - 1]))
        end_line--;
      line = line.substr(0, end_line);
      if (line_number == 1)
        short_buffer.append(line);
      else {
        if (!long_pipe) {
          if (line_number > 2)
            long_buffer.append(escape_newlines_please ? "\\n" : "\n");
          long_buffer.append(line);
        } else {
          if (perfdata_already_filled)
            pd_buffer.append(" ");
          pd_buffer.append(line);
        }
      }
    }
    start_line = pos_line;
    line_number++;
  }
}

}  // namespace com::centreon::common

/**
 * @brief in case of db insertions we need to ensure that name can be stored in
 * table With it, you can reduce name size
 *
 * @param new_size
 */
void perfdata::resize_name(size_t new_size) {
  _name.resize(new_size);
}

/**
 * @brief idem of resize_name
 *
 * @param new_size
 */
void perfdata::resize_unit(size_t new_size) {
  _unit.resize(new_size);
}
namespace {

/* The grammar this parser implements, as the unit tests pin it down:
 *
 *   output   := blank* metric (blank+ metric)* blank*
 *   metric   := name '=' value unit? (';' warn (';' crit (';' min (';'
 * max)?)?)?)? name     := quoted | plain | typed quoted   := "'"
 * anything-but-a-quote "'"      -- may contain blanks typed    :=
 * ('a'|'c'|'d'|'g') '[' label ']'   -- lowercase only range    := '@'? ('~' |
 * number) (':' number?)? number   := decimal, comma accepted as the decimal
 * separator, 'nan' and 'inf' accepted, sign optional
 *
 * Everything below works on std::string_view. The parser used to walk a
 * NUL-terminated char* with strchr, strspn and strcspn, and locating the
 * decimal comma with an unbounded strchr cost it dearly: seven calls per
 * metric, each reading to the end of the whole output. Measured before the
 * rewrite, on a 3000-metric output: 2240 ns per metric where an output whose
 * numbers all carried a comma -- so where the search stopped immediately --
 * cost 286 ns. The cost was the distance to the next comma, not the comma.
 *
 * Hence the one rule that keeps this file honest: every search is bounded by
 * the field it belongs to. A metric is delimited once, its fields are split on
 * ';' once, and nothing ever looks past them.
 *
 * On a well-formed output this reads what the previous parser read. On a
 * malformed one it can differ, because splitting on ';' first keeps each field
 * in its place where the previous parser lost track: "0.5s;1s;2s" now gives a
 * critical threshold of 2 and not NaN, "1;~;5" a critical threshold of 5 and
 * not a minimum of 5, and the sixth field and beyond are ignored even if they
 * look like a metric. The unit tests pin these cases.
 */

/**
 * @brief Tell whether a byte is an ASCII blank.
 *
 * absl rather than isspace(): the latter takes an int and is undefined for a
 * negative char, which is every byte above 127 on this platform -- and metric
 * names do carry UTF-8. The previous parser worked around that with an explicit
 * "byte >= 128" clause in its name scan.
 *
 * @param c The byte.
 *
 * @return True if c is a space, a tab, a newline, a carriage return, a form
 * feed or a vertical tab.
 */
inline bool is_blank(char c) {
  return absl::ascii_isspace(static_cast<unsigned char>(c));
}

/**
 * @brief Remove the leading and trailing blanks of a view.
 *
 * @param v The view.
 *
 * @return The trimmed view, which may be empty.
 */
/* Not absl::StripAsciiWhitespace(), which does exactly this on exactly the same
 * character set -- and is 2.4 to 4.5 times slower. Measured on 2026-08-21 with
 * a dedicated micro-benchmark: 0.43 ns against 1.72 for a field with nothing to
 * strip, 1.07 against 3.21 for blanks at both ends. Abseil passes ascii_isspace
 * to std::find_if_not as a callable, walks the end with reverse iterators, and
 * builds two intermediate views; the loop below inlines the table lookup and
 * mutates the view in place.
 *
 * The stake is at most a tenth of a parse -- trim runs some six times per
 * metric, saving 1.3 ns each time, out of about 85 ns -- so this is a small win
 * kept for a documented reason, not a claim that hand-written beats the library
 * in general. */
inline std::string_view trim(std::string_view v) {
  while (!v.empty() && is_blank(v.front()))
    v.remove_prefix(1);
  while (!v.empty() && is_blank(v.back()))
    v.remove_suffix(1);
  return v;
}

/**
 * @brief Convert a number the short way of to_float() cannot handle exactly.
 *
 * @param number The number alone, its unit excluded.
 * @param comma  Offset of the decimal comma, npos if there is none.
 *
 * @return The value, NaN if the conversion failed.
 */
float to_float_slow(std::string_view number, size_t comma) {
  /* A decimal comma is rewritten into a dot, in a buffer on the stack. A number
   * longer than this buffer is not a number, so the fallback is to fail rather
   * than to allocate. Declared outside the branch because the view below
   * outlives it. */
  std::array<char, 64> fixed;
  if (comma != std::string_view::npos) {
    if (number.size() > fixed.size())
      return NAN;
    std::memcpy(fixed.data(), number.data(), number.size());
    fixed[comma] = '.';
    number = std::string_view(fixed.data(), number.size());
  }

  float value;
  if (!absl::SimpleAtof(number, &value))
    return NAN;
  return value;
}

/**
 * @brief Convert the longest numeric prefix of a field.
 *
 * The value and its unit are written with nothing in between -- "12.5MB" -- so
 * the number has to be delimited, and it is computed by the same scan. Accepts
 * what strtof accepted: an optional sign, digits with '.' or ',' as the decimal
 * separator, an optional exponent, and the words "inf", "infinity" and "nan".
 *
 * The digits are accumulated in an integer, the separator being only counted:
 * "12.5" is 125 / 10^1. The result is the float nearest to the decimal number,
 * the very one absl::SimpleAtof() returns, because there is a single rounding:
 *
 * * without decimals, the one of the integer to float conversion;
 * * with decimals, the one of the division, as long as both operands are exact
 *   floats: at most 2^24 for the integer, at most 10^10 for the power of ten.
 *
 * Anything else, exponents included, is left to to_float_slow().
 *
 * @param[in]  field    The field, blanks already trimmed.
 * @param[out] consumed How many bytes the number took, 0 if there was none.
 *
 * @return The value, NaN if the field does not start with a number.
 */
float to_float(std::string_view field, size_t* consumed) {
  /* The powers of ten a float represents exactly. */
  constexpr std::array<float, 11> powers_of_10{
      1e0f, 1e1f, 1e2f, 1e3f, 1e4f, 1e5f, 1e6f, 1e7f, 1e8f, 1e9f, 1e10f};
  constexpr uint64_t max_exact_mantissa = 1u << 24;
  /* A uint64_t holds any number of 19 digits. */
  constexpr size_t max_digits = 19;

  *consumed = 0;
  size_t i = 0;
  bool negative = false;
  if (!field.empty() && (field[0] == '+' || field[0] == '-')) {
    negative = field[0] == '-';
    ++i;
  }

  /* "inf", "infinity" and "nan", which the tests use and plugins emit. Compared
   * case-insensitively, as strtof did. */
  if (i < field.size() && absl::ascii_isalpha(field[i])) {
    const std::string_view rest = field.substr(i);
    for (std::string_view word : {"infinity", "inf", "nan"}) {
      if (absl::StartsWithIgnoreCase(rest, word)) {
        *consumed = i + word.size();
        if (word == "nan")
          return NAN;
        return negative ? -INFINITY : INFINITY;
      }
    }
    return NAN;
  }

  /* Beyond max_digits the mantissa wraps around, which is well defined on an
   * unsigned integer, and is then not used. */
  uint64_t mantissa = 0;
  auto read_digits = [&field, &i, &mantissa] {
    const size_t begin = i;
    for (; i < field.size() && absl::ascii_isdigit(field[i]); ++i)
      mantissa = mantissa * 10 + (field[i] - '0');
    return i - begin;
  };

  size_t digits = read_digits();
  size_t decimals = 0;
  size_t comma = std::string_view::npos;
  if (i < field.size() && (field[i] == '.' || field[i] == ',')) {
    if (field[i] == ',')
      comma = i;
    ++i;
    decimals = read_digits();
    digits += decimals;
  }
  /* A separator alone is not a number: "10:," has no high bound, which makes it
   * plus infinity, and not a high bound of NaN. */
  if (!digits)
    return NAN;

  /* An exponent counts only if it is complete: "12e" is the number 12 followed
   * by the unit "e", which is what strtof made of it too. */
  bool has_exponent = false;
  if (i < field.size() && (field[i] == 'e' || field[i] == 'E')) {
    size_t j = i + 1;
    if (j < field.size() && (field[j] == '+' || field[j] == '-'))
      ++j;
    const size_t exponent_begin = j;
    while (j < field.size() && absl::ascii_isdigit(field[j]))
      ++j;
    if (j > exponent_begin) {
      has_exponent = true;
      i = j;
    }
  }
  *consumed = i;

  const bool exact = !has_exponent && digits <= max_digits &&
                     (decimals == 0 || (mantissa <= max_exact_mantissa &&
                                        decimals < powers_of_10.size()));
  if (!exact)
    return to_float_slow(field.substr(0, i), comma);

  float value = static_cast<float>(mantissa);
  if (decimals)
    value /= powers_of_10[decimals];
  return negative ? -value : value;
}

/**
 * @brief Parse a threshold range.
 *
 * The grammar is Nagios': an optional '@', then either '~' for minus infinity
 * or a number, then optionally ':' and another number. Its quirks are preserved
 * as they were, because the tests pin them and plugins rely on them:
 *
 * * without a ':', the number read is the *high* bound and the low one becomes
 *   0 -- unless it is NaN, in which case it stays NaN;
 * * with a ':' and nothing usable after it, the high bound is plus infinity.
 *
 * @param[in]  field     The range field, which may be empty.
 * @param[out] low       The low bound.
 * @param[out] high      The high bound.
 * @param[out] inclusive Whether the range was prefixed with '@'.
 */
void parse_range(std::string_view field,
                 float* low,
                 float* high,
                 bool* inclusive) {
  field = trim(field);
  *inclusive = false;
  if (!field.empty() && field.front() == '@') {
    *inclusive = true;
    field.remove_prefix(1);
  }

  float low_value;
  if (!field.empty() && field.front() == '~') {
    low_value = -INFINITY;
    field.remove_prefix(1);
  } else {
    size_t consumed = 0;
    low_value = to_float(field, &consumed);
    field.remove_prefix(consumed);
  }

  float high_value;
  if (field.empty() || field.front() != ':') {
    high_value = low_value;
    if (!std::isnan(low_value))
      low_value = 0.0f;
  } else {
    field.remove_prefix(1);
    size_t consumed = 0;
    high_value = to_float(field, &consumed);
    if (!consumed)
      high_value = INFINITY;
  }

  *low = low_value;
  *high = high_value;
}

/**
 * @brief Split off the next ';'-separated field of a metric.
 *
 * @param[in,out] fields What is left of the metric after the '='. Advanced past
 *                       the field returned, and past its separator.
 *
 * @return The field, which may be empty -- ";;" is two empty fields, and the
 * grammar allows them.
 */
std::string_view next_field(std::string_view* fields) {
  const size_t semicolon = fields->find(';');
  if (semicolon == std::string_view::npos) {
    const std::string_view field = *fields;
    *fields = std::string_view();
    return field;
  }
  const std::string_view field = fields->substr(0, semicolon);
  fields->remove_prefix(semicolon + 1);
  return field;
}

/**
 * @brief Strip the quotes and the type prefix of a metric name.
 *
 * @param[in,out] name The raw name, quotes and type prefix included.
 *
 * @return The data type the prefix announced, gauge if it announced none.
 */
perfdata::data_type strip_name(std::string_view* name) {
  /* One leading and one trailing quote, then blanks: a name written
   * "'  \n time'" keeps its inner blanks and loses its outer ones. */
  if (!name->empty() && name->front() == '\'')
    name->remove_prefix(1);
  if (!name->empty() && name->back() == '\'')
    name->remove_suffix(1);
  *name = trim(*name);

  /* Lowercase only, and only when the name ends with ']': "g[foo]" is a gauge
   * named foo, "G[foo]" is a metric named "G[foo]". That is what the previous
   * strncmp did, and widening it would silently rename metrics. */
  /* Three bytes is enough to strip: "g[]" leaves an empty name, which the
   * caller then rejects as a metric without a name -- which is what the
   * previous parser did with it too. Requiring four would have made "g[]=1" a
   * metric literally called "g[]". */
  if (name->size() >= 3 && name->back() == ']' && (*name)[1] == '[') {
    perfdata::data_type type;
    switch (name->front()) {
      case 'a':
        type = perfdata::data_type::absolute;
        break;
      case 'c':
        type = perfdata::data_type::counter;
        break;
      case 'd':
        type = perfdata::data_type::derive;
        break;
      case 'g':
        type = perfdata::data_type::gauge;
        break;
      default:
        return perfdata::data_type::gauge;
    }
    name->remove_prefix(2);
    name->remove_suffix(1);
    return type;
  }
  return perfdata::data_type::gauge;
}

/**
 * @brief Quote the first bytes of a view, for an error message.
 *
 * @param v     The view.
 * @param count How many bytes to show at most.
 *
 * @return A view of at most count bytes. The previous parser built a
 * fmt::string_view of ten bytes without checking that ten were left, and read
 * past the end of the output on a short one.
 */
std::string_view excerpt(std::string_view v, size_t count = 40) {
  return v.substr(0, std::min(count, v.size()));
}

}  // namespace

/**
 * @brief Parse perfdata string as given by plugin.
 *
 * @param host_id The host id of the service with this perfdata
 * @param service_id The service id of the service with this perfdata
 * @param str The perfdata string to parse
 * @param logger The logger to complain to
 *
 * @return The metrics that were read, in the order the plugin wrote them.
 *
 */
std::vector<perfdata> perfdata::parse_perfdata(
    uint32_t host_id,
    uint32_t service_id,
    std::string_view str,
    const std::shared_ptr<spdlog::logger>& logger) {
  std::vector<perfdata> retval;
  /* Every metric carries exactly one '=', so counting them gives the exact
   * number of metrics on a well-formed output and one allocation for the whole
   * collection. A stray '=' inside a quoted label only makes the reservation
   * generous, never short: over-reserving wastes a few bytes, growing from zero
   * would reallocate log2(N) times and move every element already in. The scan
   * is one pass over a string the parser is about to read anyway. */
  retval.reserve(std::count(str.begin(), str.end(), '='));
  /* The names seen so far, as views into str: the caller's buffer outlives this
   * call, and nothing here copies a name twice. */
  absl::flat_hash_set<std::string_view> seen_names;

  auto id = [host_id, service_id] {
    if (host_id || service_id)
      return fmt::format("({}:{})", host_id, service_id);
    else
      return std::string();
  };

  std::string_view remaining = trim(str);
  /* The macro evaluates its arguments whatever the level: without this test,
   * id() would be formatted on every call. */
  if (logger->should_log(spdlog::level::debug))
    SPDLOG_LOGGER_DEBUG(logger,
                        "storage: parsing service {} perfdata string '{}'",
                        id(), remaining);

  while (!remaining.empty()) {
    /* Where the metric starts, so that an error message can quote it whole. */
    const char* const metric_begin = remaining.data();

    /* The name, up to the '=' or a blank, quotes honoured: a quoted name may
     * contain both. */
    bool in_quote = false;
    size_t name_end = 0;
    while (name_end < remaining.size()) {
      const char c = remaining[name_end];
      if (c == '\'')
        in_quote = !in_quote;
      else if (!in_quote && (c == '=' || is_blank(c)))
        break;
      ++name_end;
    }

    std::string_view raw_name = remaining.substr(0, name_end);
    remaining.remove_prefix(name_end);

    perfdata p;
    std::string_view name = raw_name;
    p._value_type = strip_name(&name);

    bool empty_name = false;
    bool error = false;
    if (name.empty()) {
      empty_name = true;
      error = true;
    } else if (seen_names.contains(name)) {
      logger->warn(
          "storage: The metric '{}' appears several times in the output "
          "\"{}\": you will lose any new occurence of this metric",
          name, str);
      error = true;
    }

    /* Whatever the name was, the '=' has to be there. An output such as
     * "metric1= 10" -- a blank between the sign and the value -- is rejected as
     * it always was, and the metric after it is still read. */
    const bool missing_equal = remaining.empty() || remaining.front() != '=';
    if (missing_equal)
      error = true;
    else
      remaining.remove_prefix(1);

    /* The whole metric, delimited once: everything below searches inside this
     * view and never past it. This is what the rewrite is about.
     *
     * A lambda and not is_blank itself: a function name passed to find_if
     * decays to a pointer that GCC does not inline, which cost an indirect call
     * per byte -- about 140 of the 3,974 instructions a one-metric parse took
     * when it was measured with callgrind, on 2026-12-18. */
    const size_t metric_end = std::find_if(remaining.begin(), remaining.end(),
                                           [](char c) { return is_blank(c); }) -
                              remaining.begin();
    std::string_view fields = remaining.substr(0, metric_end);
    remaining.remove_prefix(metric_end);
    const std::string_view metric(metric_begin,
                                  fields.data() + fields.size() - metric_begin);

    if (empty_name)
      logger->error("In service {}, metric name empty in '{}'", id(),
                    excerpt(metric));
    else if (missing_equal)
      logger->warn(
          "invalid perfdata format in service {}: equal sign not present or "
          "misplaced in '{}'",
          id(), excerpt(metric));

    if (error) {
      remaining = trim(remaining);
      continue;
    }

    /* Value and unit share the first field, with nothing in between. */
    const std::string_view first = next_field(&fields);
    size_t consumed = 0;
    p.value(to_float(first, &consumed));
    if (std::isnan(p.value())) {
      logger->warn(
          "storage: invalid perfdata format in service {}: no numeric value "
          "after equal sign in '{}'",
          id(), excerpt(metric));
      remaining = trim(remaining);
      continue;
    }
    p._unit.assign(first.substr(consumed));

    {
      float low, high;
      bool mode;
      parse_range(next_field(&fields), &low, &high, &mode);
      p.warning(high);
      p.warning_low(low);
      p.warning_mode(mode);
    }
    {
      float low, high;
      bool mode;
      parse_range(next_field(&fields), &low, &high, &mode);
      p.critical(high);
      p.critical_low(low);
      p.critical_mode(mode);
    }
    {
      size_t ignored = 0;
      p.min(to_float(trim(next_field(&fields)), &ignored));
      p.max(to_float(trim(next_field(&fields)), &ignored));
    }

    p._name.assign(name);
    /* In a quoted label, a quote is escaped by doubling it ('d''Or'). */
    if (!raw_name.empty() && raw_name.front() == '\'' &&
        p._name.find("''") != std::string::npos)
      absl::StrReplaceAll({{"''", "'"}}, &p._name);

    logger->trace(
        "storage: got new perfdata (name={}, value={}, unit={}, warning={}, "
        "critical={}, min={}, max={})",
        p.name(), p.value(), p.unit(), p.warning(), p.critical(), p.min(),
        p.max());

    seen_names.insert(name);
    retval.push_back(std::move(p));

    remaining = trim(remaining);
  }
  return retval;
}
