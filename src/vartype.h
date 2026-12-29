// vartype.h
//
// Typed values of the variable driver and their big endian register image.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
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

#ifndef VSCPL2DRV_VARIABLE_VARTYPE_H
#define VSCPL2DRV_VARIABLE_VARTYPE_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace vscpvar {

/*!
  The remote variable types of the VSCP specification (and of the MDF).
  String, Date and Time are not numbers: they can not be measured, scaled,
  aggregated or reported as measurements.
*/
enum class VarType {
  Bool,
  Int8,
  UInt8,
  Int16,
  UInt16,
  Int32,
  UInt32,
  Int64,
  UInt64,
  Float,
  Double,
  String, ///< UTF-8 text in a fixed number of bytes, NUL padded
  Date,   ///< YY YY MM DD (16-bit year, MSB first), all zero = no date
  Time    ///< HH MM SS
};

/// Default and max size (bytes) of a string variable
constexpr size_t STRING_DEFAULT_SIZE = 64;
constexpr size_t STRING_MAX_SIZE     = 1024;

/*!
  Parse a type name. Takes the remote variable names of the VSCP
  specification ("bool", "int8_t" ... "uint64_t", "float", "double",
  "string", "date", "time") and their synonyms ("boolean", "char", "byte",
  "short", "integer", "long", "ulong", "int8" ... "uint64", "float32",
  "float64", "str", "text").
  @return true if the name is known
*/
bool
parseVarType(const std::string &name, VarType &type);

const char *
varTypeName(VarType type);

/// Size of the type in bytes (0 for String: the size is set per variable)
size_t
varTypeSize(VarType type);

bool
varTypeIsFloat(VarType type);

/// True for the types that hold a number (Bool included)
bool
varTypeIsNumeric(VarType type);

/*!
  A typed value, kept as its big endian register image (MSB first, as the
  VSCP specification stores remote variables in register space).
*/
class VarValue {

public:
  /*!
    @param type The type
    @param stringSize Bytes of a String (ignored for the other types),
      1 to STRING_MAX_SIZE
  */
  explicit VarValue(VarType type = VarType::Double, size_t stringSize = STRING_DEFAULT_SIZE);

  /// A zero value of the same type (and string size)
  // Copies touch the string buffer only for strings: values are copied for every event
  VarValue(const VarValue &other) { copyFrom(other); }
  VarValue(VarValue &&other) noexcept { moveFrom(other); }
  VarValue &operator=(const VarValue &other)
  {
    if (this != &other) {
      copyFrom(other);
    }
    return *this;
  }
  VarValue &operator=(VarValue &&other) noexcept
  {
    if (this != &other) {
      moveFrom(other);
    }
    return *this;
  }

  VarValue blank() const { return VarValue(m_type, m_size); }

  VarType type() const { return m_type; }
  size_t size() const { return m_size; }
  bool isNumeric() const { return varTypeIsNumeric(m_type); }

  /// The register image (size() bytes, MSB first)
  const uint8_t *bytes() const { return buf(); }

  /// Set one byte of the register image. Offset must be < size().
  void setByte(size_t offset, uint8_t value);

  /*!
    Set from a double. Integers are rounded to nearest and clamped to the
    range of the type, bool is true for a non zero value, a String gets the
    number as text.
    @return false (and the value is left unchanged) for NaN, and for Date
      and Time
  */
  bool setDouble(double value);

  /// The value as a double (64-bit integers may lose precision, 0 for
  /// String, Date and Time)
  double toDouble() const;

  /// Set from signed / unsigned integers without going over double
  void setInt64(int64_t value);
  void setUInt64(uint64_t value);
  int64_t toInt64() const;
  uint64_t toUInt64() const;
  bool toBool() const;

  /*!
    Set from JSON: a bool, a number or a string with a number
    (decimal, or hexadecimal starting with "0x"). A String takes any text
    (and numbers and bools as text) that fits in its size, a Date takes
    "YYYY-MM-DD" and a Time "HH:MM:SS" (or "HH:MM"); an empty string sets
    a Date or Time to all zero.
    @return false if the JSON value can not be used
  */
  bool setJson(const nlohmann::json &j);

  /// Set a String from text. @return false if it does not fit
  bool setText(const std::string &text);

  /*!
    The value as JSON: bool, integer or floating point number; text for a
    String; "YYYY-MM-DD" for a Date and "HH:MM:SS" for a Time ("" when it
    is all zero)
  */
  nlohmann::json toJson() const;

  /// The value as text (for logging, the MDF and the text protocol)
  std::string toString() const;

  bool operator==(const VarValue &other) const;
  bool operator!=(const VarValue &other) const { return !(*this == other); }

private:
  void copyFrom(const VarValue &other)
  {
    m_type = other.m_type;
    m_size = other.m_size;
    memcpy(m_small, other.m_small, sizeof(m_small));
    if ((VarType::String == m_type) || !m_text.empty()) {
      m_text = other.m_text;
    }
  }
  void moveFrom(VarValue &other)
  {
    m_type = other.m_type;
    m_size = other.m_size;
    memcpy(m_small, other.m_small, sizeof(m_small));
    if ((VarType::String == m_type) || !m_text.empty()) {
      m_text = std::move(other.m_text);
    }
  }

  void storeUnsigned(uint64_t raw);
  uint64_t loadUnsigned() const;

  // Numbers, dates and times are kept in m_small (no allocation: values are
  // made and copied for every event), strings in m_text
  uint8_t *buf() { return (VarType::String == m_type) ? m_text.data() : m_small; }
  const uint8_t *buf() const { return (VarType::String == m_type) ? m_text.data() : m_small; }

  VarType m_type;
  size_t m_size;
  uint8_t m_small[8];
  std::vector<uint8_t> m_text;
};

} // namespace vscpvar

#endif
