// ArduinoJson with the settings the scoreboard needs; include this instead of <ArduinoJson.h>.
#pragma once

// Timestamps (1.8e9 s, with fractions) must be written in full: by default numbers from 1e7 on are
// written as 9 significant digits with an exponent ("1.80000006e9"), which loses the seconds' fractions.
#define ARDUINOJSON_POSITIVE_EXPONENTIATION_THRESHOLD 1e16
#define ARDUINOJSON_USE_DOUBLE 1
#define ARDUINOJSON_USE_LONG_LONG 1

#include <ArduinoJson.h>
