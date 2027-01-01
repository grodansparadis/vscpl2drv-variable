// varstore.cpp
//
// The variables of the driver: configuration, update from VSCP events,
// aggregation, layout in the Level II register space, persistence and the
// in-memory MDF that describes them.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2027 Ake Hedman and contributors, the VSCP Project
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

#include "varstore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <vscp-class.h>
#include <vscp-type.h>
#include "measurement.h"

using json = nlohmann::json;

namespace vscpvar {

///////////////////////////////////////////////////////////////////////////////
//                              Helpers
///////////////////////////////////////////////////////////////////////////////

bool
parseAggFunction(const std::string &name, AggFunction &func)
{
  static const std::map<std::string, AggFunction> names = {
    { "mean", AggFunction::Mean },     { "average", AggFunction::Mean }, { "median", AggFunction::Median },
    { "stddev", AggFunction::StdDev }, { "sum", AggFunction::Sum },      { "min", AggFunction::Min },
    { "max", AggFunction::Max },       { "count", AggFunction::Count },
  };
  std::string lower = name;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
  auto it = names.find(lower);
  if (it == names.end()) {
    return false;
  }
  func = it->second;
  return true;
}

const char *
aggFunctionName(AggFunction func)
{
  switch (func) {
    case AggFunction::Mean:
      return "mean";
    case AggFunction::Median:
      return "median";
    case AggFunction::StdDev:
      return "stddev";
    case AggFunction::Sum:
      return "sum";
    case AggFunction::Min:
      return "min";
    case AggFunction::Max:
      return "max";
    case AggFunction::Count:
      return "count";
  }
  return "mean";
}

// A register address or offset: a number, or a string in decimal or
// hexadecimal ("0x...")
static bool
parseAddress(const json &j, uint32_t &out)
{
  try {
    if (j.is_number_unsigned()) {
      uint64_t v = j.get<uint64_t>();
      if (v > 0xffffffff) {
        return false;
      }
      out = static_cast<uint32_t>(v);
      return true;
    }
    if (j.is_number_integer()) {
      int64_t v = j.get<int64_t>();
      if ((v < 0) || (v > 0xffffffff)) {
        return false;
      }
      out = static_cast<uint32_t>(v);
      return true;
    }
    if (j.is_string()) {
      std::string s = j.get<std::string>();
      size_t pos    = 0;
      uint64_t v    = std::stoull(s, &pos, 0);
      if ((pos != s.size()) || (v > 0xffffffff)) {
        return false;
      }
      out = static_cast<uint32_t>(v);
      return true;
    }
  }
  catch (...) {
  }
  return false;
}

// A period in seconds: a number, or a string with a number followed by
// s, m, h or d ("15m", "1h", "1d")
static bool
parsePeriod(const json &j, int64_t &out)
{
  try {
    if (j.is_number_integer() || j.is_number_unsigned()) {
      out = j.get<int64_t>();
      return out > 0;
    }
    if (j.is_string()) {
      std::string s = j.get<std::string>();
      size_t pos    = 0;
      int64_t v     = std::stoll(s, &pos, 10);
      std::string suffix = s.substr(pos);
      int64_t mult       = 1;
      if (suffix.empty() || ("s" == suffix)) {
        mult = 1;
      }
      else if ("m" == suffix) {
        mult = 60;
      }
      else if ("h" == suffix) {
        mult = 3600;
      }
      else if ("d" == suffix) {
        mult = 86400;
      }
      else {
        return false;
      }
      out = v * mult;
      return out > 0;
    }
  }
  catch (...) {
  }
  return false;
}

// GUID with "*" for bytes that can be anything, "-" or "" for any GUID
static bool
parseGuidFilter(const std::string &str, uint8_t *guid, uint8_t *mask)
{
  memset(guid, 0, 16);
  memset(mask, 0, 16);

  if (str.empty() || ("-" == str)) {
    return true;
  }

  std::vector<std::string> parts;
  std::stringstream ss(str);
  std::string part;
  while (std::getline(ss, part, ':')) {
    parts.push_back(part);
  }
  if (16 != parts.size()) {
    return false;
  }

  for (size_t i = 0; i < 16; i++) {
    std::string p = parts[i];
    p.erase(std::remove_if(p.begin(), p.end(), ::isspace), p.end());
    if ("*" == p) {
      continue;
    }
    try {
      size_t pos = 0;
      unsigned long v = std::stoul(p, &pos, 16);
      if ((pos != p.size()) || (v > 0xff)) {
        return false;
      }
      guid[i] = static_cast<uint8_t>(v);
      mask[i] = 0xff;
    }
    catch (...) {
      return false;
    }
  }
  return true;
}

static bool
validName(const std::string &name)
{
  if (name.empty() || (name.size() > 64)) {
    return false;
  }
  for (unsigned char c : name) {
    if (!(std::isalnum(c) || ('_' == c) || ('-' == c) || ('.' == c))) {
      return false;
    }
  }
  return true;
}

static std::string
xmlEscape(const std::string &str)
{
  std::string out;
  out.reserve(str.size());
  for (char c : str) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '\'':
        out += "&apos;";
        break;
      default:
        out += c;
    }
  }
  return out;
}

static int
optInt(const json &j, const char *key, int min, int max, std::string &err)
{
  if (!j.contains(key)) {
    return -1;
  }
  if (!j[key].is_number_integer()) {
    err = std::string("'") + key + "' must be an integer";
    return -2;
  }
  int v = j[key].get<int>();
  if ((v < min) || (v > max)) {
    err = std::string("'") + key + "' is out of range";
    return -2;
  }
  return v;
}

// Start of the data after the GUID that CLASS2.LEVEL1 events carry
static size_t
dataOffset(const vscpEvent *pev)
{
  if ((pev->vscp_class >= 512) && (pev->vscp_class < 1024)) {
    return 16;
  }
  return 0;
}

// The measurement in an event (every measurement class and coding)
static bool
measurementOf(const vscpEvent *pev, measurement &m)
{
  return decodeMeasurement(pev->vscp_class, pev->vscp_type, pev->pdata, pev->pdata ? pev->sizeData : 0, m);
}

static int64_t
steadyMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
    .count();
}

///////////////////////////////////////////////////////////////////////////////
//                              Aggregate
///////////////////////////////////////////////////////////////////////////////

void
Aggregate::clear()
{
  count = 0;
  mean  = 0;
  m2    = 0;
  sum   = 0;
  min   = 0;
  max   = 0;
  samples.clear();
}

void
Aggregate::add(double value)
{
  if (std::isnan(value)) {
    return;
  }
  count++;
  if (1 == count) {
    min = max = value;
  }
  else {
    min = std::min(min, value);
    max = std::max(max, value);
  }
  sum += value;
  double delta = value - mean;
  mean += delta / static_cast<double>(count);
  m2 += delta * (value - mean);
  if (AggFunction::Median == function) {
    samples.push_back(value);
  }
}

double
Aggregate::result() const
{
  switch (function) {
    case AggFunction::Mean:
      return mean;
    case AggFunction::Median: {
      if (samples.empty()) {
        return 0;
      }
      std::vector<double> sorted = samples;
      std::sort(sorted.begin(), sorted.end());
      size_t n = sorted.size();
      return (n % 2) ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0;
    }
    case AggFunction::StdDev:
      return (count > 1) ? std::sqrt(m2 / static_cast<double>(count - 1)) : 0.0;
    case AggFunction::Sum:
      return sum;
    case AggFunction::Min:
      return min;
    case AggFunction::Max:
      return max;
    case AggFunction::Count:
      return static_cast<double>(count);
  }
  return 0;
}

///////////////////////////////////////////////////////////////////////////////
//                             Configuration
///////////////////////////////////////////////////////////////////////////////

static bool
parseSource(const json &j, const VarValue &proto, EventSource &src, std::string &err)
{
  if (!j.is_object()) {
    err = "a source must be an object";
    return false;
  }

  if (!j.contains("class") || !j["class"].is_number_integer()) {
    err = "a source must have a numeric 'class'";
    return false;
  }
  src.vscpClass = j["class"].get<int>();
  if ((src.vscpClass < 0) || (src.vscpClass > 0xffff)) {
    err = "source 'class' is out of range";
    return false;
  }

  if (j.contains("type")) {
    if (!j["type"].is_number_integer()) {
      err = "source 'type' must be an integer";
      return false;
    }
    src.vscpType = j["type"].get<int>();
    if ((src.vscpType < 0) || (src.vscpType > 0xffff)) {
      err = "source 'type' is out of range";
      return false;
    }
  }

  if (j.contains("guid")) {
    if (!j["guid"].is_string() || !parseGuidFilter(j["guid"].get<std::string>(), src.guid, src.guidMask)) {
      err = "source 'guid' must be 16 hex bytes separated by ':' ('*' for any byte)";
      return false;
    }
  }

  if (-2 == (src.sensorIndex = optInt(j, "sensor-index", 0, 255, err))) {
    return false;
  }
  if (-2 == (src.zone = optInt(j, "zone", 0, 255, err))) {
    return false;
  }
  if (-2 == (src.subzone = optInt(j, "subzone", 0, 255, err))) {
    return false;
  }
  if (-2 == (src.unit = optInt(j, "unit", 0, 255, err))) {
    return false;
  }

  if (j.contains("value")) {
    VarValue test = proto.blank();
    if (!test.setJson(j["value"])) {
      err = "source 'value' is not valid for the variable type";
      return false;
    }
    src.constant = j["value"];
  }

  if (j.contains("factor")) {
    if (!j["factor"].is_number()) {
      err = "source 'factor' must be a number";
      return false;
    }
    src.factor = j["factor"].get<double>();
  }

  if (j.contains("offset")) {
    if (!j["offset"].is_number()) {
      err = "source 'offset' must be a number";
      return false;
    }
    src.offset = j["offset"].get<double>();
  }

  if (!proto.isNumeric() && !src.constant) {
    err = std::string("a ") + varTypeName(proto.type()) +
          " variable can not take a measurement: give the source a 'value' to set";
    return false;
  }

  return true;
}

bool
VariableStore::configure(const json &config, std::string &err)
{
  std::lock_guard<std::mutex> lock(m_mutex);

  m_vars.clear();
  m_byName.clear();
  m_byOffset.clear();

  uint32_t base = 0;
  if (config.contains("register-base") && !parseAddress(config["register-base"], base)) {
    err = "'register-base' must be a register address";
    return false;
  }

  if (!config.contains("variables")) {
    return true;
  }
  if (!config["variables"].is_array()) {
    err = "'variables' must be an array";
    return false;
  }

  uint64_t cursor = base;

  for (const auto &jv : config["variables"]) {

    Variable var;

    if (!jv.is_object()) {
      err = "each variable must be an object";
      return false;
    }

    if (!jv.contains("name") || !jv["name"].is_string() || !validName(jv["name"].get<std::string>())) {
      err = "each variable needs a 'name' of 1-64 characters (letters, digits, '_', '-', '.')";
      return false;
    }
    var.name           = jv["name"].get<std::string>();
    std::string prefix = "variable '" + var.name + "': ";

    if (m_byName.count(var.name)) {
      err = prefix + "the name is used more than once";
      return false;
    }

    VarType type;
    if (!jv.contains("type") || !jv["type"].is_string() || !parseVarType(jv["type"].get<std::string>(), type)) {
      err = prefix + "'type' is missing or unknown";
      return false;
    }
    size_t stringSize = STRING_DEFAULT_SIZE;
    if (jv.contains("size")) {
      if (VarType::String != type) {
        err = prefix + "'size' is only for string variables";
        return false;
      }
      if (!jv["size"].is_number_unsigned() || (jv["size"].get<uint64_t>() < 1) ||
          (jv["size"].get<uint64_t>() > STRING_MAX_SIZE)) {
        err = prefix + "'size' must be 1 to " + std::to_string(STRING_MAX_SIZE) + " (bytes)";
        return false;
      }
      stringSize = jv["size"].get<size_t>();
    }
    var.value        = VarValue(type, stringSize);
    var.defaultValue = VarValue(type, stringSize);

    if (jv.contains("default") && !var.defaultValue.setJson(jv["default"])) {
      err = prefix + "'default' is not valid for the type";
      return false;
    }
    var.value = var.defaultValue;

    if (jv.contains("access")) {
      std::string access = jv["access"].is_string() ? jv["access"].get<std::string>() : "";
      if ("r" == access) {
        var.writable = false;
      }
      else if (("rw" == access) || ("w" == access)) {
        var.writable = true;
      }
      else {
        err = prefix + "'access' must be \"r\" or \"rw\"";
        return false;
      }
    }

    if (jv.contains("persistent")) {
      if (!jv["persistent"].is_boolean()) {
        err = prefix + "'persistent' must be true or false";
        return false;
      }
      var.persistent = jv["persistent"].get<bool>();
    }

    if (jv.contains("description") && jv["description"].is_string()) {
      var.description = jv["description"].get<std::string>();
    }
    if (jv.contains("unit") && jv["unit"].is_string()) {
      var.unit = jv["unit"].get<std::string>();
    }

    if (jv.contains("source")) {
      const json &js = jv["source"];
      std::vector<json> list;
      if (js.is_array()) {
        list.assign(js.begin(), js.end());
      }
      else {
        list.push_back(js);
      }
      for (const auto &item : list) {
        EventSource src;
        std::string serr;
        if (!parseSource(item, var.value, src, serr)) {
          err = prefix + serr;
          return false;
        }
        var.sources.push_back(src);
      }
    }

    if (jv.contains("aggregate")) {
      const json &ja = jv["aggregate"];
      if (!var.sources.empty()) {
        err = prefix + "a variable can have 'source' or 'aggregate', not both";
        return false;
      }
      if (var.writable) {
        err = prefix + "an aggregate variable is read only (access \"r\")";
        return false;
      }
      if (!var.value.isNumeric()) {
        err = prefix + "an aggregate variable must have a numeric type";
        return false;
      }
      if (!ja.is_object()) {
        err = prefix + "'aggregate' must be an object";
        return false;
      }
      Aggregate agg;
      if (!ja.contains("variable") || !ja["variable"].is_string()) {
        err = prefix + "'aggregate' needs the name of the 'variable' to aggregate";
        return false;
      }
      agg.sourceName = ja["variable"].get<std::string>();
      if (!ja.contains("function") || !ja["function"].is_string() ||
          !parseAggFunction(ja["function"].get<std::string>(), agg.function)) {
        err = prefix + "aggregate 'function' must be mean, median, stddev, sum, min, max or count";
        return false;
      }
      if (!ja.contains("period") || !parsePeriod(ja["period"], agg.periodSec)) {
        err = prefix + "aggregate 'period' must be seconds or a string like \"15m\", \"1h\" or \"1d\"";
        return false;
      }
      var.aggregate = agg;
    }

    // Place the variable in register space
    uint32_t offset;
    if (jv.contains("offset")) {
      if (!parseAddress(jv["offset"], offset)) {
        err = prefix + "'offset' must be a register address";
        return false;
      }
    }
    else {
      if (cursor > 0xffffffff) {
        err = prefix + "does not fit in register space";
        return false;
      }
      offset = static_cast<uint32_t>(cursor);
    }
    if (static_cast<uint64_t>(offset) + var.size() > STD_REG_AREA_START) {
      err = prefix + "is placed in the standard register area (0xFFFF0000-0xFFFFFFFF)";
      return false;
    }
    var.offset = offset;
    cursor     = std::max<uint64_t>(cursor, static_cast<uint64_t>(offset) + var.size());

    m_byName[var.name] = m_vars.size();
    m_vars.push_back(var);
  }

  // Overlap check
  for (size_t i = 0; i < m_vars.size(); i++) {
    auto it = m_byOffset.find(m_vars[i].offset);
    if (it != m_byOffset.end()) {
      err = "variables '" + m_vars[it->second].name + "' and '" + m_vars[i].name + "' overlap in register space";
      return false;
    }
    m_byOffset[m_vars[i].offset] = i;
  }
  const Variable *prev = nullptr;
  for (const auto &item : m_byOffset) {
    const Variable &v = m_vars[item.second];
    if (prev && (static_cast<uint64_t>(prev->offset) + prev->size() > v.offset)) {
      err = "variables '" + prev->name + "' and '" + v.name + "' overlap in register space";
      return false;
    }
    prev = &v;
  }

  // Resolve aggregate sources
  for (size_t i = 0; i < m_vars.size(); i++) {
    if (!m_vars[i].aggregate) {
      continue;
    }
    Aggregate &agg = *m_vars[i].aggregate;
    auto it        = m_byName.find(agg.sourceName);
    if (it == m_byName.end()) {
      err = "variable '" + m_vars[i].name + "': aggregates unknown variable '" + agg.sourceName + "'";
      return false;
    }
    if (it->second == i) {
      err = "variable '" + m_vars[i].name + "': can not aggregate itself";
      return false;
    }
    if (!m_vars[it->second].value.isNumeric()) {
      err = "variable '" + m_vars[i].name + "': can not aggregate the " +
            varTypeName(m_vars[it->second].value.type()) + " variable '" + agg.sourceName + "'";
      return false;
    }
    agg.sourceIndex = it->second;
    m_vars[it->second].dependents.push_back(i);
  }

  // No loops of aggregates
  for (size_t i = 0; i < m_vars.size(); i++) {
    size_t steps = 0;
    size_t cur   = i;
    while (m_vars[cur].aggregate) {
      cur = m_vars[cur].aggregate->sourceIndex;
      if ((cur == i) || (++steps > m_vars.size())) {
        err = "variable '" + m_vars[i].name + "': aggregates form a loop";
        return false;
      }
    }
  }

  return true;
}

void
VariableStore::setChangeListener(ChangeListener listener)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_listener = std::move(listener);
}

void
VariableStore::setStructureListener(StructureListener listener)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_structureListener = std::move(listener);
}

CreateResult
VariableStore::create(const VariableSpec &spec, int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return createLocked(spec, now);
}

CreateResult
VariableStore::createLocked(const VariableSpec &spec, int64_t now)
{
  if (!validName(spec.name)) {
    return CreateResult::InvalidName;
  }
  if (m_byName.count(spec.name)) {
    return CreateResult::Exists;
  }
  if ((VarType::String == spec.type) && ((spec.stringSize < 1) || (spec.stringSize > STRING_MAX_SIZE))) {
    return CreateResult::InvalidSize;
  }

  Variable var;
  var.name         = spec.name;
  var.description  = spec.description;
  var.unit         = spec.unit;
  var.value        = VarValue(spec.type, spec.stringSize);
  var.defaultValue = var.value;
  var.writable     = true;
  var.persistent   = spec.persistent;
  var.created      = true;
  if (spec.value) {
    if (spec.value->is_null() || !var.value.setJson(*spec.value)) {
      return CreateResult::InvalidValue;
    }
  }

  // After the last variable (holes left by deleted ones are not reused)
  uint64_t end = 0;
  for (const auto &v : m_vars) {
    if (!v.deleted) {
      end = std::max<uint64_t>(end, static_cast<uint64_t>(v.offset) + v.size());
    }
  }
  if (end + var.size() > STD_REG_AREA_START) {
    return CreateResult::NoRoom;
  }
  var.offset = static_cast<uint32_t>(end);
  if (spec.value) {
    var.updates    = 1;
    var.lastUpdate = now;
    var.lastChange = now;
  }

  size_t index      = m_vars.size();
  m_byName[var.name] = index;
  m_byOffset[var.offset] = index;
  m_vars.push_back(var);

  if (m_structureListener) {
    m_structureListener(m_vars[index], true);
  }
  return CreateResult::Ok;
}

RemoveResult
VariableStore::remove(const std::string &name)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_byName.find(name);
  if (it == m_byName.end()) {
    return RemoveResult::NoSuchVariable;
  }
  Variable &var = m_vars[it->second];
  if (!var.created) {
    return RemoveResult::Configured;
  }
  m_byOffset.erase(var.offset);
  m_byName.erase(it);
  var.deleted = true;
  if (m_structureListener) {
    m_structureListener(var, false);
  }
  return RemoveResult::Ok;
}

void
VariableStore::setNodeInfo(const NodeInfo &info)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_node = info;
}

NodeInfo
VariableStore::nodeInfo() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_node;
}

size_t
VariableStore::size() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_byName.size();
}

std::optional<Variable>
VariableStore::get(const std::string &name) const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_byName.find(name);
  if (it == m_byName.end()) {
    return std::nullopt;
  }
  return m_vars[it->second];
}

std::vector<std::string>
VariableStore::names() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<std::string> list;
  for (const auto &v : m_vars) {
    if (!v.deleted) {
      list.push_back(v.name);
    }
  }
  return list;
}

uint32_t
VariableStore::registerEnd() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  uint32_t end = 0;
  for (const auto &v : m_vars) {
    if (!v.deleted) {
      end = std::max<uint32_t>(end, v.offset + static_cast<uint32_t>(v.size()));
    }
  }
  return end;
}

///////////////////////////////////////////////////////////////////////////////
//                          Updates and aggregation
///////////////////////////////////////////////////////////////////////////////

void
VariableStore::startPeriod(Aggregate &agg, int64_t now)
{
  int64_t rem     = now % agg.periodSec;
  agg.periodStart = now - ((rem < 0) ? rem + agg.periodSec : rem);
  agg.started     = true;
}

// Set a variable and give the aggregates that use it a sample. 'now' is
// the time of the sample.
void
VariableStore::commit(size_t index, const VarValue &newValue, int64_t now)
{
  Variable &var = m_vars[index];
  bool changed  = (var.value != newValue);
  var.value     = newValue;
  var.updates++;
  var.lastUpdate = now;
  if (changed) {
    var.lastChange = now;
  }

  if (m_listener) {
    m_listener(var, changed);
  }

  for (size_t d : var.dependents) {
    Variable &dv   = m_vars[d];
    Aggregate &agg = *dv.aggregate;

    if (!agg.started) {
      startPeriod(agg, now);
    }
    else if (now >= agg.periodStart + agg.periodSec) {
      // The period ended without a tick (the sample belongs to a later one)
      if (agg.count) {
        VarValue result = dv.value.blank();
        if (result.setDouble(agg.result())) {
          commit(d, result, agg.periodStart + agg.periodSec - 1);
        }
      }
      agg.clear();
      startPeriod(agg, now);
    }

    agg.add(newValue.toDouble());
  }
}

void
VariableStore::tick(int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);

  // Process aggregates fed by other aggregates after their source, so the
  // last result of a period ends up in the period it belongs to
  std::vector<std::pair<size_t, size_t>> order; // depth, index
  for (size_t i = 0; i < m_vars.size(); i++) {
    if (!m_vars[i].aggregate) {
      continue;
    }
    size_t depth = 0;
    size_t cur   = i;
    while (m_vars[cur].aggregate) {
      cur = m_vars[cur].aggregate->sourceIndex;
      depth++;
    }
    order.emplace_back(depth, i);
  }
  std::sort(order.begin(), order.end());

  for (const auto &item : order) {
    Variable &var  = m_vars[item.second];
    Aggregate &agg = *var.aggregate;

    if (!agg.started) {
      startPeriod(agg, now);
      continue;
    }

    if (now < agg.periodStart + agg.periodSec) {
      continue;
    }

    // The period is done. An empty period leaves the value as it was.
    if (agg.count) {
      VarValue result = var.value.blank();
      if (result.setDouble(agg.result())) {
        // Time the result to the last second of its period so an aggregate
        // of this aggregate counts it in the right period
        commit(item.second, result, agg.periodStart + agg.periodSec - 1);
      }
    }
    agg.clear();
    startPeriod(agg, now);
  }
}

SetResult
VariableStore::setValueChecked(const std::string &name, const json &value, int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_byName.find(name);
  if (it == m_byName.end()) {
    return SetResult::NoSuchVariable;
  }
  if (!m_vars[it->second].writable) {
    return SetResult::ReadOnly;
  }
  VarValue v = m_vars[it->second].value.blank();
  if (value.is_null() || !v.setJson(value)) {
    return SetResult::InvalidValue;
  }
  commit(it->second, v, now);
  return SetResult::Ok;
}

bool
VariableStore::setValue(const std::string &name, const json &value, int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_byName.find(name);
  if (it == m_byName.end()) {
    return false;
  }
  VarValue v = m_vars[it->second].value.blank();
  if (!v.setJson(value)) {
    return false;
  }
  commit(it->second, v, now);
  return true;
}

bool
VariableStore::sourceMatches(const EventSource &src, const vscpEvent *pev) const
{
  if (pev->vscp_class != src.vscpClass) {
    return false;
  }
  if ((-1 != src.vscpType) && (pev->vscp_type != src.vscpType)) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    if ((pev->GUID[i] & src.guidMask[i]) != (src.guid[i] & src.guidMask[i])) {
      return false;
    }
  }

  if ((-1 == src.sensorIndex) && (-1 == src.zone) && (-1 == src.subzone) && (-1 == src.unit)) {
    return true;
  }

  int index, zone, subzone, unit;
  measurement m;
  if (isMeasurementClass(pev->vscp_class)) {
    if (!measurementOf(pev, m)) {
      return false;
    }
    index   = m.sensorIndex;
    zone    = m.bZone ? m.zone : 0;
    subzone = m.bZone ? m.subzone : 0;
    unit    = m.unit;
  }
  else {
    // Most other events have index, zone and subzone in the first bytes
    size_t off = dataOffset(pev);
    if ((nullptr == pev->pdata) || (pev->sizeData < off + 3)) {
      return false;
    }
    index   = pev->pdata[off];
    zone    = pev->pdata[off + 1];
    subzone = pev->pdata[off + 2];
    unit    = -1;
  }

  if ((-1 != src.sensorIndex) && (index != src.sensorIndex)) {
    return false;
  }
  if ((-1 != src.zone) && (zone != src.zone)) {
    return false;
  }
  if ((-1 != src.subzone) && (subzone != src.subzone)) {
    return false;
  }
  if ((-1 != src.unit) && (unit != src.unit)) {
    return false;
  }
  return true;
}

size_t
VariableStore::handleEvent(const vscpEvent *pev, int64_t now)
{
  if (nullptr == pev) {
    return 0;
  }

  std::lock_guard<std::mutex> lock(m_mutex);

  size_t updated = 0;
  bool haveValue = false;
  bool triedValue = false;
  double measured = 0;

  for (size_t i = 0; i < m_vars.size(); i++) {
    Variable &var = m_vars[i];
    for (const auto &src : var.sources) {
      if (!sourceMatches(src, pev)) {
        continue;
      }

      VarValue v = var.value.blank();
      if (src.constant) {
        if (!v.setJson(*src.constant)) {
          continue;
        }
      }
      else {
        if (!triedValue) {
          measurement m;
          haveValue  = measurementOf(pev, m);
          measured   = m.value;
          triedValue = true;
        }
        if (!haveValue || !v.setDouble(measured * src.factor + src.offset)) {
          continue;
        }
      }

      commit(i, v, now);
      updated++;
      break; // First matching source of a variable wins
    }
  }

  return updated;
}

void
VariableStore::resetToDefaultsLocked(int64_t now)
{
  for (auto &var : m_vars) {
    if (var.deleted) {
      continue;
    }
    bool changed = (var.value != var.defaultValue);
    var.value    = var.defaultValue;
    if (changed) {
      var.lastChange = now;
    }
    if (var.aggregate) {
      var.aggregate->clear();
      startPeriod(*var.aggregate, now);
    }
    if (changed && m_listener) {
      m_listener(var, true);
    }
  }
  memset(m_userId, 0, sizeof(m_userId));
  m_errorCounter = 0;
  m_pageSelect   = 0;
}

void
VariableStore::resetToDefaults(int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  resetToDefaultsLocked(now);
}

void
VariableStore::countError()
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_errorCounter < 0xff) {
    m_errorCounter++;
  }
}

///////////////////////////////////////////////////////////////////////////////
//                            Register space
///////////////////////////////////////////////////////////////////////////////

uint8_t
VariableStore::readStdRegister(uint32_t address) const
{
  // Level II: max frame size this node can handle (512)
  if (STD_REG_AREA_START == address) {
    return (VSCP_LEVEL2_MAXDATA >> 8) & 0xff;
  }
  if (STD_REG_AREA_START + 1 == address) {
    return VSCP_LEVEL2_MAXDATA & 0xff;
  }

  if (address < STD_REG_LEVEL1_BASE + 0x80) {
    return 0;
  }

  uint32_t reg = address - STD_REG_LEVEL1_BASE; // 0x80 - 0xFF

  if ((reg >= VSCP_STD_REGISTER_GUID) && (reg < VSCP_STD_REGISTER_GUID + 16)) {
    return m_node.guid[reg - VSCP_STD_REGISTER_GUID];
  }

  if (reg >= VSCP_STD_REGISTER_DEVICE_URL) {
    size_t idx = reg - VSCP_STD_REGISTER_DEVICE_URL;
    return (idx < m_node.mdfUrl.size()) ? static_cast<uint8_t>(m_node.mdfUrl[idx]) : 0;
  }

  if ((reg >= VSCP_STD_REGISTER_USER_ID) && (reg < VSCP_STD_REGISTER_USER_ID + 5)) {
    return m_userId[reg - VSCP_STD_REGISTER_USER_ID];
  }

  if ((reg >= VSCP_STD_REGISTER_USER_MANDEV_ID) && (reg < VSCP_STD_REGISTER_USER_MANDEV_ID + 4)) {
    return (m_node.manufacturerId >> (8 * (3 - (reg - VSCP_STD_REGISTER_USER_MANDEV_ID)))) & 0xff;
  }

  if ((reg >= VSCP_STD_REGISTER_USER_MANSUBDEV_ID) && (reg < VSCP_STD_REGISTER_USER_MANSUBDEV_ID + 4)) {
    return (m_node.subDeviceId >> (8 * (3 - (reg - VSCP_STD_REGISTER_USER_MANSUBDEV_ID)))) & 0xff;
  }

  switch (reg) {
    case VSCP_STD_REGISTER_ALARM_STATUS:
      return 0;
    case VSCP_STD_REGISTER_MAJOR_VERSION:
      return 1;
    case VSCP_STD_REGISTER_MINOR_VERSION:
      return 0;
    case VSCP_STD_REGISTER_ERROR_COUNTER:
      return m_errorCounter;
    case VSCP_STD_REGISTER_NICKNAME_ID:
      return 0xff; // A Level II node has no nickname
    case VSCP_STD_REGISTER_PAGE_SELECT_MSB:
      return (m_pageSelect >> 8) & 0xff;
    case VSCP_STD_REGISTER_PAGE_SELECT_LSB:
      return m_pageSelect & 0xff;
    case VSCP_STD_REGISTER_FIRMWARE_MAJOR:
      return m_node.firmwareMajor;
    case VSCP_STD_REGISTER_FIRMWARE_MINOR:
      return m_node.firmwareMinor;
    case VSCP_STD_REGISTER_FIRMWARE_SUBMINOR:
      return m_node.firmwareSubMinor;
    case VSCP_STD_REGISTER_BOOT_LOADER:
      return 0xff; // No boot loader
    case VSCP_STD_REGISTER_BUFFER_SIZE:
      return 0; // Deprecated
    case VSCP_STD_REGISTER_PAGES_COUNT:
      return 1; // Deprecated, the register space is not paged
    case VSCP_STD_REGISTER_NICKNAME_ID_MSB:
      return 0xff;
    default:
      return 0; // Family, device type, firmware code and reserved
  }
}

void
VariableStore::writeStdRegister(uint32_t address, uint8_t value, int64_t now)
{
  if (address < STD_REG_LEVEL1_BASE + 0x80) {
    return; // Read only or not implemented
  }

  uint32_t reg = address - STD_REG_LEVEL1_BASE;

  if ((reg >= VSCP_STD_REGISTER_USER_ID) && (reg < VSCP_STD_REGISTER_USER_ID + 5)) {
    m_userId[reg - VSCP_STD_REGISTER_USER_ID] = value;
    return;
  }

  switch (reg) {
    case VSCP_STD_REGISTER_ERROR_COUNTER:
      m_errorCounter = value;
      break;
    case VSCP_STD_REGISTER_PAGE_SELECT_MSB:
      m_pageSelect = static_cast<uint16_t>((value << 8) | (m_pageSelect & 0xff));
      break;
    case VSCP_STD_REGISTER_PAGE_SELECT_LSB:
      m_pageSelect = static_cast<uint16_t>((m_pageSelect & 0xff00) | value);
      break;
    case VSCP_STD_REGISTER_NODE_RESET:
      // 0x55 followed by 0xAA within one second restores the defaults
      if (0x55 == value) {
        m_resetArmedAt = steadyMs();
      }
      else if ((0xAA == value) && (m_resetArmedAt >= 0) && (steadyMs() - m_resetArmedAt <= 1000)) {
        m_resetArmedAt = -1;
        resetToDefaultsLocked(now);
      }
      else {
        m_resetArmedAt = -1;
      }
      break;
    default:
      break; // Read only
  }
}

std::vector<uint8_t>
VariableStore::readRegisters(uint32_t address, uint16_t count)
{
  std::lock_guard<std::mutex> lock(m_mutex);

  count = std::min(count, MAX_REGISTER_READ);
  std::vector<uint8_t> data(count, 0);

  for (uint16_t i = 0; i < count; i++) {
    uint64_t a = static_cast<uint64_t>(address) + i;
    if (a > 0xffffffff) {
      break;
    }
    uint32_t addr = static_cast<uint32_t>(a);

    if (addr >= STD_REG_AREA_START) {
      data[i] = readStdRegister(addr);
      continue;
    }

    auto it = m_byOffset.upper_bound(addr);
    if (it == m_byOffset.begin()) {
      continue;
    }
    --it;
    const Variable &var = m_vars[it->second];
    if (addr < static_cast<uint64_t>(var.offset) + var.size()) {
      data[i] = var.value.bytes()[addr - var.offset];
    }
  }

  return data;
}

void
VariableStore::writeRegisters(uint32_t address, const std::vector<uint8_t> &data, int64_t now)
{
  std::lock_guard<std::mutex> lock(m_mutex);

  std::map<size_t, VarValue> pending; // variable index -> new value

  for (size_t i = 0; i < data.size(); i++) {
    uint64_t a = static_cast<uint64_t>(address) + i;
    if (a > 0xffffffff) {
      break;
    }
    uint32_t addr = static_cast<uint32_t>(a);

    if (addr >= STD_REG_AREA_START) {
      writeStdRegister(addr, data[i], now);
      continue;
    }

    auto it = m_byOffset.upper_bound(addr);
    if (it == m_byOffset.begin()) {
      continue;
    }
    --it;
    const Variable &var = m_vars[it->second];
    if ((addr >= static_cast<uint64_t>(var.offset) + var.size()) || !var.writable) {
      continue;
    }

    auto p = pending.find(it->second);
    if (p == pending.end()) {
      p = pending.emplace(it->second, var.value).first;
    }
    p->second.setByte(addr - var.offset, data[i]);
  }

  for (const auto &item : pending) {
    commit(item.first, item.second, now);
  }
}

///////////////////////////////////////////////////////////////////////////////
//                             Persistence
///////////////////////////////////////////////////////////////////////////////

bool
VariableStore::load(const std::string &path, std::string &err)
{
  json j;
  try {
    std::ifstream in(path);
    if (!in.is_open()) {
      err = "no persistence file '" + path + "'";
      return false;
    }
    in >> j;
  }
  catch (const std::exception &e) {
    err = std::string("failed to parse persistence file: ") + e.what();
    return false;
  }

  std::lock_guard<std::mutex> lock(m_mutex);

  if (j.contains("user-id") && j["user-id"].is_array()) {
    for (size_t i = 0; (i < 5) && (i < j["user-id"].size()); i++) {
      if (j["user-id"][i].is_number_unsigned()) {
        m_userId[i] = static_cast<uint8_t>(j["user-id"][i].get<unsigned>() & 0xff);
      }
    }
  }

  // Created variables that were persistent: create them again
  if (j.contains("created") && j["created"].is_array()) {
    for (const auto &jc : j["created"]) {
      VariableSpec spec;
      if (!jc.is_object() || !jc.contains("name") || !jc["name"].is_string() || !jc.contains("type") ||
          !jc["type"].is_string() || !parseVarType(jc["type"].get<std::string>(), spec.type)) {
        continue;
      }
      spec.name       = jc["name"].get<std::string>();
      spec.persistent = true;
      if (jc.contains("size") && jc["size"].is_number_unsigned()) {
        spec.stringSize = jc["size"].get<size_t>();
      }
      if (jc.contains("description") && jc["description"].is_string()) {
        spec.description = jc["description"].get<std::string>();
      }
      if (jc.contains("unit") && jc["unit"].is_string()) {
        spec.unit = jc["unit"].get<std::string>();
      }
      if (jc.contains("value") && !jc["value"].is_null()) {
        spec.value = jc["value"];
      }
      // Without the listener: this is the state at start, not a client action
      StructureListener listener;
      std::swap(listener, m_structureListener);
      CreateResult res = createLocked(spec, 0);
      std::swap(listener, m_structureListener);
      if (CreateResult::Ok == res) {
        Variable &var = m_vars.back();
        var.updates = var.lastUpdate = var.lastChange = 0;
      }
    }
  }

  if (j.contains("variables") && j["variables"].is_object()) {
    for (auto &var : m_vars) {
      if (var.created) {
        continue;
      }
      if (!var.persistent || !j["variables"].contains(var.name)) {
        continue;
      }
      const json &jv = j["variables"][var.name];
      const json &value = (jv.is_object() && jv.contains("value")) ? jv["value"] : jv;
      VarValue v = var.value.blank();
      if (!value.is_null() && v.setJson(value)) {
        var.value = v;
      }
    }
  }

  return true;
}

bool
VariableStore::save(const std::string &path, std::string &err) const
{
  json j;
  {
    std::lock_guard<std::mutex> lock(m_mutex);

    j["version"]  = 1;
    j["saved"]    = static_cast<int64_t>(time(nullptr));
    j["user-id"]  = json::array();
    for (uint8_t b : m_userId) {
      j["user-id"].push_back(b);
    }
    j["variables"] = json::object();
    j["created"]   = json::array();
    for (const auto &var : m_vars) {
      if (!var.persistent || var.deleted) {
        continue;
      }
      if (var.created) {
        json jc = { { "name", var.name },
                    { "type", varTypeName(var.value.type()) },
                    { "value", var.value.toJson() } };
        if (VarType::String == var.value.type()) {
          jc["size"] = var.size();
        }
        if (!var.description.empty()) {
          jc["description"] = var.description;
        }
        if (!var.unit.empty()) {
          jc["unit"] = var.unit;
        }
        j["created"].push_back(jc);
        continue;
      }
      j["variables"][var.name] = { { "type", varTypeName(var.value.type()) }, { "value", var.value.toJson() } };
    }
  }

  try {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
      std::filesystem::create_directories(p.parent_path());
    }
    std::string tmp = path + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out.is_open()) {
        err = "can not write '" + tmp + "'";
        return false;
      }
      out << j.dump(2) << std::endl;
      if (!out.good()) {
        err = "failed to write '" + tmp + "'";
        return false;
      }
    }
    std::filesystem::rename(tmp, p);
  }
  catch (const std::exception &e) {
    err = std::string("failed to save variables: ") + e.what();
    return false;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
//                                 MDF
///////////////////////////////////////////////////////////////////////////////

std::string
VariableStore::mdf() const
{
  std::lock_guard<std::mutex> lock(m_mutex);

  char date[16];
  time_t t = time(nullptr);
  struct tm tmv;
#ifdef WIN32
  gmtime_s(&tmv, &t);
#else
  gmtime_r(&t, &tmv);
#endif
  strftime(date, sizeof(date), "%Y-%m-%d", &tmv);

  std::ostringstream regs;
  std::ostringstream rvars;

  for (const auto &var : m_vars) {

    if (var.deleted) {
      continue;
    }

    std::string access = var.writable ? "rw" : "r";

    // Description: the configured text followed by what the driver knows
    std::vector<std::string> parts;
    if (!var.description.empty()) {
      parts.push_back(var.description);
    }
    if (var.aggregate) {
      parts.push_back(std::string(aggFunctionName(var.aggregate->function)) + " of " + var.aggregate->sourceName +
                      " over " + std::to_string(var.aggregate->periodSec) + " s");
    }
    if (!var.unit.empty()) {
      parts.push_back("Unit: " + var.unit);
    }
    if (var.persistent) {
      parts.push_back("Persistent");
    }
    std::string desc;
    for (const auto &p : parts) {
      if (!desc.empty()) {
        desc += " ";
      }
      desc += p;
      if ('.' != p.back()) {
        desc += ".";
      }
    }

    regs << "      <reg name=\"" << xmlEscape(var.name) << "\" page=\"0\" offset=\"" << var.offset << "\"";
    if (var.size() > 1) {
      regs << " type=\"block\" span=\"" << var.size() << "\"";
    }
    regs << " access=\"" << access << "\">\n";
    regs << "        <description lang=\"en\">" << varTypeName(var.value.type()) << " variable "
         << xmlEscape(var.name) << ((var.size() > 1) ? ", MSB first." : ".") << "</description>\n";
    regs << "      </reg>\n";

    rvars << "      <remotevar name=\"" << xmlEscape(var.name) << "\" type=\"" << varTypeName(var.value.type())
          << "\" default=\"" << xmlEscape(var.defaultValue.toString()) << "\" page=\"0\" offset=\"" << var.offset
          << "\"";
    if (VarType::Bool == var.value.type()) {
      rvars << " bitpos=\"0\"";
    }
    if (VarType::String == var.value.type()) {
      rvars << " size=\"" << var.size() << "\"";
    }
    rvars << " access=\"" << access << "\">\n";
    if (!desc.empty()) {
      rvars << "        <description lang=\"en\">" << xmlEscape(desc) << "</description>\n";
    }
    rvars << "      </remotevar>\n";
  }

  std::ostringstream mdf;
  mdf << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      << "<vscp>\n"
      << "  <module>\n"
      << "    <level>2</level>\n"
      << "    <changed>" << date << "</changed>\n"
      << "    <name>" << xmlEscape(m_node.name) << "</name>\n"
      << "    <model>vscpl2drv-variable</model>\n"
      << "    <version>" << xmlEscape(m_node.version) << "</version>\n"
      << "    <description lang=\"en\">VSCP Level II variable driver. Holds " << m_byName.size()
      << " typed variables updated from VSCP events, by register writes or by aggregation of other variables. "
         "Each variable is stored MSB first in the Level II register space (page 0) at the offset given below. "
         "The VSCP standard registers are at 0xFFFFFF80-0xFFFFFFFF.</description>\n"
      << "    <infourl lang=\"en\">https://github.com/grodansparadis/vscpl2drv-variable</infourl>\n"
      << "    <buffersize>" << VSCP_LEVEL2_MAXDATA << "</buffersize>\n"
      << "    <manufacturer>\n"
      << "      <name>the VSCP Project</name>\n"
      << "    </manufacturer>\n"
      << "    <registers>\n"
      << regs.str() << "    </registers>\n"
      << "    <remotevars>\n"
      << rvars.str() << "    </remotevars>\n"
      << "  </module>\n"
      << "</vscp>\n";

  return mdf.str();
}

std::vector<std::pair<uint16_t, uint16_t>>
VariableStore::eventInterest() const
{
  std::lock_guard<std::mutex> lock(m_mutex);

  std::set<std::pair<uint16_t, uint16_t>> set;
  for (const auto &var : m_vars) {
    for (const auto &src : var.sources) {
      set.emplace(static_cast<uint16_t>(src.vscpClass),
                  static_cast<uint16_t>((-1 == src.vscpType) ? 0 : src.vscpType));
    }
  }
  return std::vector<std::pair<uint16_t, uint16_t>>(set.begin(), set.end());
}

} // namespace vscpvar
