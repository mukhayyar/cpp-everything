// The recording format must keep values exactly: these are the cases that
// ordinary JSON handling gets wrong.
#include "ce_json.hpp"

#include <cstdio>
#include <limits>

namespace {
int failures = 0;

void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

void round_trip(const char* text) {
  const std::string out = ce::json::dump(ce::json::parse(text));
  if (out != text) {
    std::printf("FAIL round trip: %s -> %s\n", text, out.c_str());
    ++failures;
  }
}
}  // namespace

int main() {
  using namespace ce::json;
  for (const char* text : {"null", "true", "[]", "{}", "0", "-1", "9223372036854775807", "-9223372036854775808",
                           "9223372036854775808", "123456789012345678901234567890", "1.0", "-0.0", "0.1",
                           "0.30000000000000004", "1e+21", "1e-07", "5e-324", "1.7976931348623157e+308",
                           "{\"$f\":\"nan\"}", "{\"$f\":\"inf\"}", "{\"$f\":\"-inf\"}", "\"a\\nb\\u0000c\"",
                           "{\"fn\":\"f\",\"args\":[[1.5,2.0],\"x\"]}"}) {
    round_trip(text);
  }
  check(parse("1").integer() != nullptr, "1 is an int");
  check(parse("1.0").number() != nullptr, "1.0 is a float");
  check(parse("9223372036854775808").big() != nullptr, "2^63 keeps its digits");
  check(*parse("\"\\ud83d\\udc4d\"").str() == "\xF0\x9F\x91\x8D", "surrogate pair becomes one character");
  check(std::isnan(*parse("{\"$f\":\"nan\"}").number()), "nan decodes");

  check(!same_double(0.0, -0.0, 0), "0.0 and -0.0 differ bit for bit");
  check(same_double(0.0, -0.0, 1), "0.0 and -0.0 are one step apart");
  check(same_double(std::nan(""), -std::nan(""), 0), "any nan equals any nan");
  const double next = std::nextafter(0.1, 1.0);
  check(!same_double(0.1, next, 0) && same_double(0.1, next, 1), "one ulp");
  check(!same_double(1.0, std::numeric_limits<double>::infinity(), 1000), "inf is never close");

  Difference d;
  check(first_difference(parse("[1,[2,3.0]]"), parse("[1,[2,3.5]]"), 0, d) && d.path == "$[1][1]", "path of the difference");
  Difference same;
  check(!first_difference(parse("{\"a\":[1,\"x\"]}"), parse("{\"a\":[1,\"x\"]}"), 0, same), "equal values");
  Difference kinds;
  check(first_difference(parse("1"), parse("1.0"), 0, kinds), "int and float are different kinds");

  if (failures == 0) std::printf("json: all checks pass\n");
  return failures == 0 ? 0 : 1;
}
