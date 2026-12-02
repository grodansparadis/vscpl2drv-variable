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
#include <string>

#include <nlohmann/json.hpp>

namespace vscpvar {

/// The value types a variable can have (the VSCP remote variable types)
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
  Double
};

/*!
  Parse a type name. Takes the remote variable names of the VSCP
  specification ("bool", "int8_t" ... "uint64_t", "float", "double") and
  their synonyms ("boolean", "char", "byte", "short", "integer", "long",
  "ulong", "int8" ... "uint64", "float32", "float64").
  @return true if the name is known
*/
bool
parseVarType(const std::string &name, VarType &type);

/// The canonical (MDF remote variable) name of a type
const char *
varTypeName(VarType type);

/// Number of bytes the type takes in register space
size_t
varTypeSize(VarType type);

/// True for float and double
bool
varTypeIsFloat(VarType type);

/*!
  A typed value, kept as its big endian register image (MSB first, as the
  VSCP specification stores remote variables in register space).
*/
class VarValue {

public:
  explicit VarValue(VarType type = VarType::Double);

  VarType type() const { return m_type; }
  size_t size() const { return varTypeSize(m_type); }

  /// The register image (size() bytes, MSB first)
  const uint8_t *bytes() const { return m_bytes; }

  /// Set one byte of the register image. Offset must be < size().
  void setByte(size_t offset, uint8_t value);

  /*!
    Set from a double. Integers are rounded to nearest and clamped to the
    range of the type, bool is true for a non zero value.
    @return false (and the value is left unchanged) for NaN
  */
  bool setDouble(double value);

  /// The value as a double (64-bit integers may lose precision)
  double toDouble() const;

  /// Set from signed / unsigned integers without going over double
  void setInt64(int64_t value);
  void setUInt64(uint64_t value);
  int64_t toInt64() const;
  uint64_t toUInt64() const;
  bool toBool() const;

  /*!
    Set from JSON: a bool, a number or a string with a number
    (decimal, or hexadecimal starting with "0x").
    @return false if the JSON value can not be used
  */
  bool setJson(const nlohmann::json &j);

  /// The value as JSON (bool, integer or floating point number)
  nlohmann::json toJson() const;

  /// The value as text (for logging and the MDF)
  std::string toString() const;

  bool operator==(const VarValue &other) const;
  bool operator!=(const VarValue &other) const { return !(*this == other); }

private:
  void storeUnsigned(uint64_t raw);
  uint64_t loadUnsigned() const;

  VarType m_type;
  uint8_t m_bytes[8];
};

} // namespace vscpvar

#endif
