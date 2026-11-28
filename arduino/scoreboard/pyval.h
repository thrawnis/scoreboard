// Small helpers that give JSON values the meaning Python gave them in the original code (sports.py,
// scoreapp.py): int(v), truthiness, "%d" formatting. The C++ port keeps the same saved data and the same
// replies as the Python version, so these matter for corrections and malformed requests.
#pragma once

#include "json.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace pyval {

// Python's int(v) for a JSON value: ints as they are, floats truncated, bools 0/1, strings parsed
// ("  12 " works, "1.5" or "x" don't). ok=false where Python raises ValueError or TypeError.
inline long toInt(JsonVariantConst v, bool &ok) {
  ok = true;
  if (v.is<bool>()) return v.as<bool>() ? 1 : 0;
  if (v.is<long long>()) return (long)v.as<long long>();
  if (v.is<double>()) {
    double d = v.as<double>();
    if (std::isnan(d) || std::isinf(d)) {
      ok = false;
      return 0;
    }
    return (long)std::trunc(d);
  }
  if (v.is<const char *>()) {
    const char *s = v.as<const char *>();
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    const char *p = s;
    if (*p == '+' || *p == '-') p++;
    if (!(*p >= '0' && *p <= '9')) {
      ok = false;
      return 0;
    }
    while (*p >= '0' && *p <= '9') p++;
    const char *q = p;
    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
    if (*q) {
      ok = false;
      return 0;
    }
    return strtol(s, nullptr, 10);
  }
  ok = false;  // None, lists, objects
  return 0;
}

// Python's `key in d` (a key whose value is null counts)
inline bool hasKey(JsonObjectConst o, const char *key) {
  if (o.isNull()) return false;
  for (JsonPairConst kv : o)
    if (!strcmp(kv.key().c_str(), key)) return true;
  return false;
}

// Python truthiness of a JSON value
inline bool truthy(JsonVariantConst v) {
  if (v.isNull()) return false;
  if (v.is<bool>()) return v.as<bool>();
  if (v.is<long long>()) return v.as<long long>() != 0;
  if (v.is<double>()) return v.as<double>() != 0.0;
  if (v.is<const char *>()) return v.as<const char *>()[0] != 0;
  if (v.is<JsonArrayConst>()) return v.as<JsonArrayConst>().size() > 0;
  if (v.is<JsonObjectConst>()) return v.as<JsonObjectConst>().size() > 0;
  return true;
}

// Python float(v) (for "secs" and "now"): numbers, bools and numeric strings; ok=false otherwise
inline double toFloat(JsonVariantConst v, bool &ok) {
  ok = true;
  if (v.is<bool>()) return v.as<bool>() ? 1.0 : 0.0;
  if (v.is<long long>() || v.is<double>()) return v.as<double>();
  if (v.is<const char *>()) {
    const char *s = v.as<const char *>();
    char *end = nullptr;
    double d = strtod(s, &end);
    while (end && (*end == ' ' || *end == '\t' || *end == '\n')) end++;
    if (end == s || (end && *end)) {
      ok = false;
      return 0;
    }
    return d;
  }
  ok = false;
  return 0;
}

inline std::string fmt(const char *f, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, f);
  vsnprintf(buf, sizeof(buf), f, ap);
  va_end(ap);
  return std::string(buf);
}

inline std::string lower(std::string s) {
  for (auto &c : s) c = (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
  return s;
}

inline std::string upper(std::string s) {
  for (auto &c : s) c = (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
  return s;
}

inline std::string strip(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r' || s[a] == '\f' || s[a] == '\v')) a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r' || s[b - 1] == '\f' ||
                   s[b - 1] == '\v'))
    b--;
  return s.substr(a, b - a);
}

// Python's str(x) for what may appear where a string is expected (team names given as numbers, ...)
inline std::string str(JsonVariantConst v) {
  if (v.isNull()) return "None";
  if (v.is<bool>()) return v.as<bool>() ? "True" : "False";
  if (v.is<const char *>()) return v.as<const char *>();
  if (v.is<long long>()) return fmt("%lld", v.as<long long>());
  if (v.is<double>()) {
    std::string out;
    serializeJson(v, out);
    return out;
  }
  std::string out;
  serializeJson(v, out);
  return out;
}

}  // namespace pyval
