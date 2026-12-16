// report.cpp
//
// A variable reported as a measurement event of this node.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors, the VSCP project
// <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "measurement.h"
#include "report.h"

using json = nlohmann::json;

bool
parseSeconds(const json &j, double &seconds)
{
  if (j.is_number()) {
    seconds = j.get<double>();
    return seconds >= 0;
  }
  if (!j.is_string()) {
    return false;
  }
  std::string s = j.get<std::string>();
  if (s.empty()) {
    return false;
  }
  double total = 0;
  size_t i     = 0;
  while (i < s.length()) {
    size_t start = i;
    while ((i < s.length()) && (isdigit(static_cast<unsigned char>(s[i])) || ('.' == s[i]))) {
      i++;
    }
    if (start == i) {
      return false;
    }
    double v = atof(s.substr(start, i - start).c_str());
    if (i == s.length()) {
      if (0 != start) {
        return false; // "1h30" : a unit is needed after the first part
      }
      total += v;
      break;
    }
    switch (s[i++]) {
      case 's': total += v; break;
      case 'm': total += v * 60; break;
      case 'h': total += v * 3600; break;
      case 'd': total += v * 86400; break;
      case 'w': total += v * 7 * 86400; break;
      default: return false;
    }
  }
  seconds = total;
  return true;
}

// The family of a class: 10, 60, 65, 70 or 85 (the X1-X4 classes too), 15, 1040, 1060; 0 if none
static uint16_t
family(uint16_t c)
{
  if ((15 == c) || (1040 == c) || (1060 == c)) {
    return c;
  }
  for (uint16_t f : { 10, 60, 65, 70, 85 }) {
    if ((c >= f) && (c <= f + 4)) {
      return f;
    }
  }
  return 0;
}

static bool
readByteOpt(const json &j, const char *name, int max, uint8_t &value, std::string &err)
{
  if (!j.contains(name)) {
    return true;
  }
  if (!j[name].is_number_integer() || (j[name].get<long long>() < 0) || (j[name].get<long long>() > max)) {
    err = std::string("'") + name + "' must be 0-" + std::to_string(max);
    return false;
  }
  value = static_cast<uint8_t>(j[name].get<int>());
  return true;
}

bool
parseReport(const json &j, reportCfg &cfg, std::string &err)
{
  cfg = reportCfg{};
  if (!j.is_object()) {
    err = "'report' must be an object";
    return false;
  }
  if (j.contains("class")) {
    if (!j["class"].is_number_integer() || (j["class"].get<long long>() < 0) || (j["class"].get<long long>() > 65535) ||
        (0 == family(static_cast<uint16_t>(j["class"].get<unsigned>())))) {
      err = "'class' must be a measurement class: 10-15, 60-74, 85-89, 1040 or 1060";
      return false;
    }
    cfg.vscpClass = static_cast<uint16_t>(j["class"].get<unsigned>());
  }
  uint16_t f = family(cfg.vscpClass);
  if (!j.contains("type") || !j["type"].is_number_integer() || (j["type"].get<long long>() < 0) ||
      (j["type"].get<long long>() > 255)) {
    err = "'type' is needed: the measurement type, 0-255 (6 is temperature)";
    return false;
  }
  cfg.vscpType = static_cast<uint16_t>(j["type"].get<unsigned>());

  bool bLevel2 = (1040 == f) || (1060 == f);
  if (!readByteOpt(j, "sensor-index", bLevel2 ? 255 : 7, cfg.sensorIndex, err) ||
      !readByteOpt(j, "unit", bLevel2 ? 255 : 3, cfg.unit, err) || !readByteOpt(j, "index", 255, cfg.index, err) ||
      !readByteOpt(j, "zone", 255, cfg.zone, err) || !readByteOpt(j, "subzone", 255, cfg.subzone, err)) {
    return false;
  }
  if (j.contains("coding")) {
    std::string c = j["coding"].is_string() ? j["coding"].get<std::string>() : "";
    if ("float" == c) {
      cfg.coding = reportCoding::FLOAT;
    }
    else if ("normalized" == c) {
      cfg.coding = reportCoding::NORMALIZED;
    }
    else if ("integer" == c) {
      cfg.coding = reportCoding::INTEGER;
    }
    else if ("string" == c) {
      cfg.coding = reportCoding::STRING;
    }
    else {
      err = "'coding' must be float, normalized, integer or string";
      return false;
    }
  }
  if (j.contains("decimals")) {
    if (!j["decimals"].is_number_integer() || (j["decimals"].get<int>() < 0) || (j["decimals"].get<int>() > 7)) {
      err = "'decimals' must be 0-7";
      return false;
    }
    cfg.decimals = j["decimals"].get<int>();
  }
  if (j.contains("interval") && !parseSeconds(j["interval"], cfg.interval)) {
    err = "'interval' must be a time like \"5m\" or seconds";
    return false;
  }
  if (j.contains("on-change")) {
    if (!j["on-change"].is_boolean()) {
      err = "'on-change' must be true or false";
      return false;
    }
    cfg.bOnChange = j["on-change"].get<bool>();
  }
  if (j.contains("min-interval") && !parseSeconds(j["min-interval"], cfg.minInterval)) {
    err = "'min-interval' must be a time like \"10s\" or seconds";
    return false;
  }
  if (j.contains("priority")) {
    if (!j["priority"].is_number_integer() || (j["priority"].get<int>() < 0) || (j["priority"].get<int>() > 7)) {
      err = "'priority' must be 0-7";
      return false;
    }
    cfg.priority = j["priority"].get<int>();
  }
  if ((cfg.interval <= 0) && !cfg.bOnChange) {
    err = "an 'interval' (\"5m\") or \"on-change\" : true is needed";
    return false;
  }
  if ((cfg.interval > 0) && (cfg.interval < 0.1)) {
    err = "'interval' must be at least 0.1 s";
    return false;
  }
  return true;
}

static void
putFloat(std::vector<uint8_t> &d, float v)
{
  uint32_t u;
  memcpy(&u, &v, 4);
  for (int i = 3; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(u >> (8 * i)));
  }
}

static void
putDouble(std::vector<uint8_t> &d, double v)
{
  uint64_t u;
  memcpy(&u, &v, 8);
  for (int i = 7; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(u >> (8 * i)));
  }
}

// A signed integer in as few bytes as hold it (at most maxBytes)
static bool
putInteger(std::vector<uint8_t> &d, double v, size_t maxBytes)
{
  if (!std::isfinite(v) || (std::fabs(v) > 9.0e18)) {
    return false;
  }
  long long n  = std::llround(v);
  size_t bytes = 1;
  while ((bytes < 8) && ((n < -(1LL << (8 * bytes - 1))) || (n > (1LL << (8 * bytes - 1)) - 1))) {
    bytes++;
  }
  if (bytes > maxBytes) {
    return false;
  }
  for (int i = static_cast<int>(bytes) - 1; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(static_cast<unsigned long long>(n) >> (8 * i)));
  }
  return true;
}

// The coding byte and the value: at most room bytes
static bool
putCoded(std::vector<uint8_t> &d, const reportCfg &cfg, double value, size_t room, std::string &err)
{
  uint8_t unitSensor = static_cast<uint8_t>(((cfg.unit & 3) << 3) | (cfg.sensorIndex & 7));
  switch (cfg.coding) {
    case reportCoding::FLOAT:
      d.push_back(static_cast<uint8_t>(0xA0 | unitSensor));
      putFloat(d, static_cast<float>(value));
      return true;

    case reportCoding::NORMALIZED:
      d.push_back(static_cast<uint8_t>(0x80 | unitSensor));
      d.push_back(static_cast<uint8_t>(cfg.decimals ? (0x80 | cfg.decimals) : 0));
      if (!putInteger(d, value * std::pow(10.0, cfg.decimals), room - 2)) {
        err = "the value " + std::to_string(value) + " does not fit in a normalized integer here";
        return false;
      }
      return true;

    case reportCoding::INTEGER:
      d.push_back(static_cast<uint8_t>(0x60 | unitSensor));
      if (!putInteger(d, value, room - 1)) {
        err = "the value " + std::to_string(value) + " does not fit in an integer here";
        return false;
      }
      return true;

    case reportCoding::STRING: {
      char buf[64];
      snprintf(buf, sizeof(buf), "%.*f", cfg.decimals, value);
      if (strlen(buf) > room - 1) {
        err = std::string("the value ") + buf + " is longer than " + std::to_string(room - 1) + " characters";
        return false;
      }
      d.push_back(static_cast<uint8_t>(0x40 | unitSensor));
      d.insert(d.end(), buf, buf + strlen(buf));
      return true;
    }
  }
  return false;
}

bool
encodeReport(const reportCfg &cfg, double value, std::vector<uint8_t> &data, std::string &err)
{
  data.clear();
  if (!std::isfinite(value)) {
    err = "the value is not a number";
    return false;
  }
  switch (family(cfg.vscpClass)) {
    case 10:
    case 15:
      return putCoded(data, cfg, value, 8, err);

    case 60:
      putDouble(data, value);
      return true;

    case 70:
      putFloat(data, static_cast<float>(value));
      return true;

    case 65:
    case 85:
      data = { cfg.index, cfg.zone, cfg.subzone };
      return putCoded(data, cfg, value, 5, err);

    case 1040: {
      data = { cfg.sensorIndex, cfg.zone, cfg.subzone, cfg.unit };
      char buf[64];
      snprintf(buf, sizeof(buf), "%.*f", cfg.decimals, value);
      data.insert(data.end(), buf, buf + strlen(buf));
      return true;
    }

    case 1060:
      data = { cfg.sensorIndex, cfg.zone, cfg.subzone, cfg.unit };
      putDouble(data, value);
      return true;
  }
  err = "not a measurement class";
  return false;
}
