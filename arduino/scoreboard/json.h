// ArduinoJson with the settings the scoreboard needs; include this instead of <ArduinoJson.h>.
#pragma once

// (Don't raise ARDUINOJSON_POSITIVE_EXPONENTIATION_THRESHOLD: numbers stored as float then crash the
// writer. Large numbers are written by fullPrecision() below instead.)
#define ARDUINOJSON_USE_DOUBLE 1
#define ARDUINOJSON_USE_LONG_LONG 1

#include <ArduinoJson.h>

#include <cmath>
#include <cstdio>
#include <string>

// ArduinoJson writes a decimal number with about 9 significant digits in all, and from 1e7 on with an
// exponent, so a timestamp loses its fraction of a second or more (1800000059.5 becomes 1.80000006e9),
// and there is no setting for it. Before a document is written out (a reply or a file), fullPrecision()
// turns each large decimal number into its exact text, to the millisecond. (Integers are written
// exactly anyway.) Only on a document that's about to be written: the text form can't be used as a
// number any more.
inline void fullPrecision(JsonVariant v) {
  if (v.is<JsonObject>()) {
    for (JsonPair kv : v.as<JsonObject>()) fullPrecision(kv.value());
  } else if (v.is<JsonArray>()) {
    for (JsonVariant x : v.as<JsonArray>()) fullPrecision(x);
  } else if (v.is<double>() && !v.is<long long>()) {  // stored as a decimal (double or float)
    double d = v.as<double>();
    if (std::fabs(d) >= 1e6 && std::isfinite(d)) {
      char buf[40];
      snprintf(buf, sizeof(buf), "%.3f", d);
      size_t n = strlen(buf);
      while (n > 0 && buf[n - 1] == '0') buf[--n] = 0;  // 59.500 -> 59.5
      if (n > 0 && buf[n - 1] == '.') buf[--n] = 0;
      v.set(serialized(std::string(buf)));
    }
  }
}
