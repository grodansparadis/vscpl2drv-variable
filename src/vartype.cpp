// vartype.cpp
//
// Typed values of the variable driver and their big endian register image.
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

#include "vartype.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <sstream>

namespace vscpvar {

bool
parseVarType(const std::string &name, VarType &type)
{
  static const std::map<std::string, VarType> names = {
    { "bool", VarType::Bool },       { "boolean", VarType::Bool },    { "int8_t", VarType::Int8 },
    { "int8", VarType::Int8 },       { "char", VarType::Int8 },       { "uint8_t", VarType::UInt8 },
    { "uint8", VarType::UInt8 },     { "byte", VarType::UInt8 },      { "int16_t", VarType::Int16 },
    { "int16", VarType::Int16 },     { "short", VarType::Int16 },     { "integer", VarType::Int16 },
    { "uint16_t", VarType::UInt16 }, { "uint16", VarType::UInt16 },   { "int32_t", VarType::Int32 },
    { "int32", VarType::Int32 },     { "long", VarType::Int32 },      { "uint32_t", VarType::UInt32 },
    { "uint32", VarType::UInt32 },   { "ulong", VarType::UInt32 },    { "int64_t", VarType::Int64 },
    { "int64", VarType::Int64 },     { "uint64_t", VarType::UInt64 }, { "uint64", VarType::UInt64 },
    { "float", VarType::Float },     { "float32", VarType::Float },   { "double", VarType::Double },
    { "float64", VarType::Double },
    { "string", VarType::String },   { "str", VarType::String },      { "text", VarType::String },
    { "date", VarType::Date },       { "time", VarType::Time },
  };

  std::string lower = name;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });

  auto it = names.find(lower);
  if (it == names.end()) {
    return false;
  }
  type = it->second;
  return true;
}

const char *
varTypeName(VarType type)
{
  switch (type) {
    case VarType::Bool:
      return "bool";
    case VarType::Int8:
      return "int8_t";
    case VarType::UInt8:
      return "uint8_t";
    case VarType::Int16:
      return "int16_t";
    case VarType::UInt16:
      return "uint16_t";
    case VarType::Int32:
      return "int32_t";
    case VarType::UInt32:
      return "uint32_t";
    case VarType::Int64:
      return "int64_t";
    case VarType::UInt64:
      return "uint64_t";
    case VarType::Float:
      return "float";
    case VarType::Double:
      return "double";
    case VarType::String:
      return "string";
    case VarType::Date:
      return "date";
    case VarType::Time:
      return "time";
  }
  return "double";
}

size_t
varTypeSize(VarType type)
{
  switch (type) {
    case VarType::Bool:
    case VarType::Int8:
    case VarType::UInt8:
      return 1;
    case VarType::Int16:
    case VarType::UInt16:
      return 2;
    case VarType::Int32:
    case VarType::UInt32:
    case VarType::Float:
      return 4;
    case VarType::Int64:
    case VarType::UInt64:
    case VarType::Double:
      return 8;
    case VarType::String:
      return 0;
    case VarType::Date:
      return 4;
    case VarType::Time:
      return 3;
  }
  return 8;
}

bool
varTypeIsFloat(VarType type)
{
  return (VarType::Float == type) || (VarType::Double == type);
}

bool
varTypeIsNumeric(VarType type)
{
  return (VarType::String != type) && (VarType::Date != type) && (VarType::Time != type);
}

// Days in a month (year for February)
static int
daysInMonth(int year, int month)
{
  static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
  if (2 == month) {
    bool leap = ((0 == year % 4) && (0 != year % 100)) || (0 == year % 400);
    return leap ? 29 : 28;
  }
  return days[month - 1];
}

// Read 'digits' decimal digits (exactly) from str at pos
static bool
readDigits(const std::string &str, size_t &pos, size_t digits, int &value)
{
  if (pos + digits > str.size()) {
    return false;
  }
  value = 0;
  for (size_t i = 0; i < digits; i++) {
    char c = str[pos + i];
    if ((c < '0') || (c > '9')) {
      return false;
    }
    value = value * 10 + (c - '0');
  }
  pos += digits;
  return true;
}

// "YYYY-MM-DD" (year 1-5 digits, 0-65535)
static bool
parseDate(const std::string &str, int &year, int &month, int &day)
{
  size_t dash = str.find('-');
  if ((std::string::npos == dash) || (0 == dash) || (dash > 5)) {
    return false;
  }
  size_t pos = 0;
  if (!readDigits(str, pos, dash, year) || ('-' != str[pos++])) {
    return false;
  }
  if (!readDigits(str, pos, 2, month) || (pos >= str.size()) || ('-' != str[pos++])) {
    return false;
  }
  if (!readDigits(str, pos, 2, day) || (pos != str.size())) {
    return false;
  }
  if ((year > 0xffff) || (month < 1) || (month > 12) || (day < 1) || (day > daysInMonth(year, month))) {
    return false;
  }
  return true;
}

// "HH:MM:SS" or "HH:MM"
static bool
parseTime(const std::string &str, int &hour, int &minute, int &second)
{
  size_t pos = 0;
  second     = 0;
  if (!readDigits(str, pos, 2, hour) || (pos >= str.size()) || (':' != str[pos++])) {
    return false;
  }
  if (!readDigits(str, pos, 2, minute)) {
    return false;
  }
  if (pos < str.size()) {
    if ((':' != str[pos++]) || !readDigits(str, pos, 2, second) || (pos != str.size())) {
      return false;
    }
  }
  return (hour <= 23) && (minute <= 59) && (second <= 59);
}

static bool
isSigned(VarType type)
{
  return (VarType::Int8 == type) || (VarType::Int16 == type) || (VarType::Int32 == type) || (VarType::Int64 == type);
}

// Range of the integer types
static int64_t
signedMin(VarType type)
{
  switch (type) {
    case VarType::Int8:
      return std::numeric_limits<int8_t>::min();
    case VarType::Int16:
      return std::numeric_limits<int16_t>::min();
    case VarType::Int32:
      return std::numeric_limits<int32_t>::min();
    default:
      return std::numeric_limits<int64_t>::min();
  }
}

static int64_t
signedMax(VarType type)
{
  switch (type) {
    case VarType::Int8:
      return std::numeric_limits<int8_t>::max();
    case VarType::Int16:
      return std::numeric_limits<int16_t>::max();
    case VarType::Int32:
      return std::numeric_limits<int32_t>::max();
    default:
      return std::numeric_limits<int64_t>::max();
  }
}

static uint64_t
unsignedMax(VarType type)
{
  switch (type) {
    case VarType::Bool:
      return 1;
    case VarType::UInt8:
      return std::numeric_limits<uint8_t>::max();
    case VarType::UInt16:
      return std::numeric_limits<uint16_t>::max();
    case VarType::UInt32:
      return std::numeric_limits<uint32_t>::max();
    default:
      return std::numeric_limits<uint64_t>::max();
  }
}

VarValue::VarValue(VarType type, size_t stringSize)
  : m_type(type)
{
  m_size = (VarType::String == type) ? std::clamp<size_t>(stringSize, 1, STRING_MAX_SIZE) : varTypeSize(type);
  memset(m_small, 0, sizeof(m_small));
  if (VarType::String == type) {
    m_text.assign(m_size, 0);
  }
}

bool
VarValue::setText(const std::string &text)
{
  if ((VarType::String != m_type) || (text.size() > m_size) || (std::string::npos != text.find('\0'))) {
    return false;
  }
  std::fill(m_text.begin(), m_text.end(), 0);
  std::copy(text.begin(), text.end(), m_text.begin());
  return true;
}

void
VarValue::setByte(size_t offset, uint8_t value)
{
  if (offset < size()) {
    buf()[offset] = value;
  }
  // A bool is a single bit (bit 0)
  if (VarType::Bool == m_type) {
    buf()[0] = buf()[0] ? 1 : 0;
  }
}

void
VarValue::storeUnsigned(uint64_t raw)
{
  if (!isNumeric()) {
    return;
  }
  size_t n = size();
  for (size_t i = 0; i < n; i++) {
    buf()[n - 1 - i] = static_cast<uint8_t>(raw & 0xff);
    raw >>= 8;
  }
}

uint64_t
VarValue::loadUnsigned() const
{
  if (!isNumeric()) {
    return 0;
  }
  uint64_t raw = 0;
  for (size_t i = 0; i < size(); i++) {
    raw = (raw << 8) | buf()[i];
  }
  return raw;
}

void
VarValue::setInt64(int64_t value)
{
  if (VarType::String == m_type) {
    setText(std::to_string(value));
    return;
  }
  if (!isNumeric()) {
    return;
  }
  if (varTypeIsFloat(m_type)) {
    setDouble(static_cast<double>(value));
    return;
  }
  if (VarType::Bool == m_type) {
    buf()[0] = value ? 1 : 0;
    return;
  }
  if (isSigned(m_type)) {
    value = std::clamp(value, signedMin(m_type), signedMax(m_type));
    storeUnsigned(static_cast<uint64_t>(value));
  }
  else {
    uint64_t u = (value < 0) ? 0 : static_cast<uint64_t>(value);
    storeUnsigned(std::min(u, unsignedMax(m_type)));
  }
}

void
VarValue::setUInt64(uint64_t value)
{
  if (VarType::String == m_type) {
    setText(std::to_string(value));
    return;
  }
  if (!isNumeric()) {
    return;
  }
  if (varTypeIsFloat(m_type)) {
    setDouble(static_cast<double>(value));
    return;
  }
  if (VarType::Bool == m_type) {
    buf()[0] = value ? 1 : 0;
    return;
  }
  if (isSigned(m_type)) {
    uint64_t max = static_cast<uint64_t>(signedMax(m_type));
    storeUnsigned(static_cast<uint64_t>(std::min(value, max)));
  }
  else {
    storeUnsigned(std::min(value, unsignedMax(m_type)));
  }
}

bool
VarValue::setDouble(double value)
{
  if (std::isnan(value)) {
    return false;
  }

  if (VarType::String == m_type) {
    std::ostringstream ss;
    ss.precision(15);
    ss << value;
    return setText(ss.str());
  }
  if (!isNumeric()) {
    return false;
  }

  switch (m_type) {

    case VarType::Bool:
      buf()[0] = (0.0 != value) ? 1 : 0;
      return true;

    case VarType::Float: {
      float f = static_cast<float>(value);
      uint32_t raw;
      memcpy(&raw, &f, sizeof(raw));
      storeUnsigned(raw);
      return true;
    }

    case VarType::Double: {
      uint64_t raw;
      memcpy(&raw, &value, sizeof(raw));
      storeUnsigned(raw);
      return true;
    }

    default:
      break;
  }

  double r = std::round(value);

  if (isSigned(m_type)) {
    // 2^63 is exactly representable, INT64_MAX is not
    if (r >= 9223372036854775808.0) {
      setInt64(std::numeric_limits<int64_t>::max());
    }
    else if (r < -9223372036854775808.0) {
      setInt64(std::numeric_limits<int64_t>::min());
    }
    else {
      setInt64(static_cast<int64_t>(r));
    }
  }
  else {
    if (r <= 0) {
      setUInt64(0);
    }
    else if (r >= 18446744073709551616.0) {
      setUInt64(std::numeric_limits<uint64_t>::max());
    }
    else {
      setUInt64(static_cast<uint64_t>(r));
    }
  }
  return true;
}

int64_t
VarValue::toInt64() const
{
  switch (m_type) {
    case VarType::Bool:
      return buf()[0] ? 1 : 0;
    case VarType::Int8:
      return static_cast<int8_t>(loadUnsigned());
    case VarType::Int16:
      return static_cast<int16_t>(loadUnsigned());
    case VarType::Int32:
      return static_cast<int32_t>(loadUnsigned());
    case VarType::Int64:
      return static_cast<int64_t>(loadUnsigned());
    case VarType::UInt8:
    case VarType::UInt16:
    case VarType::UInt32:
      return static_cast<int64_t>(loadUnsigned());
    case VarType::UInt64: {
      uint64_t u = loadUnsigned();
      return (u > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
               ? std::numeric_limits<int64_t>::max()
               : static_cast<int64_t>(u);
    }
    case VarType::Float:
    case VarType::Double: {
      double d = toDouble();
      if (std::isnan(d)) {
        return 0;
      }
      if (d >= 9223372036854775808.0) {
        return std::numeric_limits<int64_t>::max();
      }
      if (d < -9223372036854775808.0) {
        return std::numeric_limits<int64_t>::min();
      }
      return static_cast<int64_t>(std::llround(d));
    }
    case VarType::String:
    case VarType::Date:
    case VarType::Time:
      return 0;
  }
  return 0;
}

uint64_t
VarValue::toUInt64() const
{
  if (isSigned(m_type) || varTypeIsFloat(m_type)) {
    int64_t v = toInt64();
    return (v < 0) ? 0 : static_cast<uint64_t>(v);
  }
  if (VarType::Bool == m_type) {
    return buf()[0] ? 1 : 0;
  }
  return loadUnsigned();
}

bool
VarValue::toBool() const
{
  if (!isNumeric()) {
    return std::any_of(buf(), buf() + m_size, [](uint8_t b) { return 0 != b; });
  }
  if (varTypeIsFloat(m_type)) {
    return 0.0 != toDouble();
  }
  return 0 != loadUnsigned();
}

double
VarValue::toDouble() const
{
  switch (m_type) {
    case VarType::Float: {
      uint32_t raw = static_cast<uint32_t>(loadUnsigned());
      float f;
      memcpy(&f, &raw, sizeof(f));
      return f;
    }
    case VarType::Double: {
      uint64_t raw = loadUnsigned();
      double d;
      memcpy(&d, &raw, sizeof(d));
      return d;
    }
    case VarType::UInt64:
      return static_cast<double>(loadUnsigned());
    default:
      return static_cast<double>(toInt64());
  }
}

bool
VarValue::setJson(const nlohmann::json &j)
{
  if (VarType::String == m_type) {
    if (j.is_string()) {
      return setText(j.get<std::string>());
    }
    if (j.is_boolean()) {
      return setText(j.get<bool>() ? "true" : "false");
    }
    if (j.is_number()) {
      return setText(j.dump());
    }
    return false;
  }

  if ((VarType::Date == m_type) || (VarType::Time == m_type)) {
    if (!j.is_string()) {
      return false;
    }
    std::string str = j.get<std::string>();
    if (str.empty()) {
      std::fill(buf(), buf() + m_size, 0);
      return true;
    }
    int a, b, c;
    if (VarType::Date == m_type) {
      if (!parseDate(str, a, b, c)) {
        return false;
      }
      m_small[0] = static_cast<uint8_t>((a >> 8) & 0xff);
      m_small[1] = static_cast<uint8_t>(a & 0xff);
      m_small[2] = static_cast<uint8_t>(b);
      m_small[3] = static_cast<uint8_t>(c);
    }
    else {
      if (!parseTime(str, a, b, c)) {
        return false;
      }
      m_small[0] = static_cast<uint8_t>(a);
      m_small[1] = static_cast<uint8_t>(b);
      m_small[2] = static_cast<uint8_t>(c);
    }
    return true;
  }

  if (j.is_boolean()) {
    setInt64(j.get<bool>() ? 1 : 0);
    return true;
  }
  if (j.is_number_unsigned()) {
    setUInt64(j.get<uint64_t>());
    return true;
  }
  if (j.is_number_integer()) {
    setInt64(j.get<int64_t>());
    return true;
  }
  if (j.is_number_float()) {
    return setDouble(j.get<double>());
  }
  if (j.is_string()) {
    std::string str = j.get<std::string>();
    std::string lower = str;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
    if ("true" == lower) {
      setInt64(1);
      return true;
    }
    if ("false" == lower) {
      setInt64(0);
      return true;
    }
    try {
      size_t pos = 0;
      if ((lower.size() > 2) && ('0' == lower[0]) && ('x' == lower[1])) {
        uint64_t u = std::stoull(lower.substr(2), &pos, 16);
        if (pos != lower.size() - 2) {
          return false;
        }
        // A hex value is the bit pattern for integers
        if (isSigned(m_type) || varTypeIsFloat(m_type) || VarType::Bool == m_type) {
          if (varTypeIsFloat(m_type)) {
            setDouble(static_cast<double>(u));
          }
          else if (VarType::Bool == m_type) {
            setInt64(u ? 1 : 0);
          }
          else {
            storeUnsigned(u);
          }
        }
        else {
          setUInt64(u);
        }
        return true;
      }
      if (!varTypeIsFloat(m_type) && (std::string::npos == lower.find_first_of(".e"))) {
        if ('-' == lower[0]) {
          int64_t v = std::stoll(lower, &pos, 10);
          if (pos != lower.size()) {
            return false;
          }
          setInt64(v);
        }
        else {
          uint64_t u = std::stoull(lower, &pos, 10);
          if (pos != lower.size()) {
            return false;
          }
          setUInt64(u);
        }
        return true;
      }
      double d = std::stod(lower, &pos);
      if (pos != lower.size()) {
        return false;
      }
      return setDouble(d);
    }
    catch (...) {
      return false;
    }
  }
  return false;
}

nlohmann::json
VarValue::toJson() const
{
  if (!isNumeric()) {
    return toString();
  }
  if (VarType::Bool == m_type) {
    return toBool();
  }
  if (varTypeIsFloat(m_type)) {
    double d = toDouble();
    if (!std::isfinite(d)) {
      return nullptr; // JSON has no NaN/inf
    }
    return d;
  }
  if (VarType::UInt64 == m_type) {
    return toUInt64();
  }
  return toInt64();
}

std::string
VarValue::toString() const
{
  if (VarType::String == m_type) {
    auto end = std::find(m_text.begin(), m_text.end(), 0);
    return std::string(m_text.begin(), end);
  }
  if ((VarType::Date == m_type) || (VarType::Time == m_type)) {
    if (!toBool()) {
      return ""; // All zero: not set
    }
    char text[16];
    if (VarType::Date == m_type) {
      snprintf(text, sizeof(text), "%04u-%02u-%02u", (static_cast<unsigned>(m_small[0]) << 8) | m_small[1],
               m_small[2], m_small[3]);
    }
    else {
      snprintf(text, sizeof(text), "%02u:%02u:%02u", m_small[0], m_small[1], m_small[2]);
    }
    return text;
  }
  if (VarType::Bool == m_type) {
    return toBool() ? "true" : "false";
  }
  if (VarType::UInt64 == m_type) {
    return std::to_string(toUInt64());
  }
  if (varTypeIsFloat(m_type)) {
    std::ostringstream ss;
    ss.precision((VarType::Float == m_type) ? 9 : 17);
    ss << toDouble();
    return ss.str();
  }
  return std::to_string(toInt64());
}

bool
VarValue::operator==(const VarValue &other) const
{
  return (m_type == other.m_type) && (m_size == other.m_size) && (0 == memcmp(buf(), other.buf(), m_size));
}

} // namespace vscpvar
