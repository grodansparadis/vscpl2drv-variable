// report.h
//
// A variable reported as a measurement event of this node: the event's
// class, type and data from the configuration and the value.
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

#ifndef VSCPL2DRV_VARIABLE_REPORT_H
#define VSCPL2DRV_VARIABLE_REPORT_H

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

/// How the value is written in a coded measurement (data coding byte bits 7-5)
enum class reportCoding { FLOAT, NORMALIZED, INTEGER, STRING };

/// The "report" of a variable
struct reportCfg {
  uint16_t vscpClass  = 10; ///< A measurement class: 10-14, 15, 60-74, 85-89, 1040, 1060
  uint16_t vscpType   = 0;  ///< The event's type
  uint8_t sensorIndex = 0;
  uint8_t unit        = 0;
  uint8_t index       = 0;
  uint8_t zone        = 0;
  uint8_t subzone     = 0;
  reportCoding coding = reportCoding::FLOAT;
  int decimals        = 2; ///< For normalized and string codings
  double interval     = 0; ///< Seconds between reports (0: none)
  bool bOnChange      = false;
  double minInterval  = 0; ///< On change: at most one report each this long
  int priority        = 3; ///< 0 (highest) - 7
};

/*!
  Read a "report" object
  @param j The object
  @param cfg Set from it
  @param err Set to what is wrong
  @return true if it is right
*/
bool
parseReport(const nlohmann::json &j, reportCfg &cfg, std::string &err);

/*!
  The data of the report event for a value
  @param cfg The report
  @param value The value
  @param data Set to the event data
  @param err Set if the value can not be written as configured
  @return true on success
*/
bool
encodeReport(const reportCfg &cfg, double value, std::vector<uint8_t> &data, std::string &err);

/// Seconds from "90s", "15m", "1h30m", "1d", "2w" or a number
bool
parseSeconds(const nlohmann::json &j, double &seconds);

#endif
