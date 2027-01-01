// varstore.h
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

#ifndef VSCPL2DRV_VARIABLE_VARSTORE_H
#define VSCPL2DRV_VARIABLE_VARSTORE_H

#include "vartype.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <vscp.h>

namespace vscpvar {

/// First address of the Level II standard register area
constexpr uint32_t STD_REG_AREA_START = 0xFFFF0000;

/// The Level I standard registers (0x80-0xFF) are mirrored here
constexpr uint32_t STD_REG_LEVEL1_BASE = 0xFFFFFF00;

/// Max number of registers in one read (VSCP2_TYPE_PROTOCOL_READ_REGISTER)
constexpr uint16_t MAX_REGISTER_READ = 508;

/// Result of VariableStore::setValue
enum class SetResult { Ok, NoSuchVariable, ReadOnly, InvalidValue };

/// Result of VariableStore::create
enum class CreateResult { Ok, InvalidName, Exists, InvalidType, InvalidSize, InvalidValue, NoRoom };

/// Result of VariableStore::remove
enum class RemoveResult { Ok, NoSuchVariable, Configured };

/// A variable created at runtime (by a client), not by the configuration
struct VariableSpec {
  std::string name;
  VarType type      = VarType::Double;
  size_t stringSize = STRING_DEFAULT_SIZE; ///< Only for String
  bool persistent   = false;
  std::string description;
  std::string unit;
  std::optional<nlohmann::json> value; ///< Start value (else zero)
};

/// Statistics an aggregate variable can hold
enum class AggFunction { Mean, Median, StdDev, Sum, Min, Max, Count };

bool
parseAggFunction(const std::string &name, AggFunction &func);

const char *
aggFunctionName(AggFunction func);

/*!
  An event that updates a variable. Fields left at -1 (or an empty GUID
  mask) match anything.
*/
struct EventSource {
  int vscpClass   = -1; ///< VSCP class (required in the configuration)
  int vscpType    = -1; ///< VSCP type, -1 for all types of the class
  uint8_t guid[16]     = { 0 };
  uint8_t guidMask[16] = { 0 }; ///< 0xff for bytes that must be equal to guid
  int sensorIndex = -1;
  int zone        = -1;
  int subzone     = -1;
  int unit        = -1; ///< Measurement unit (measurements only)

  /// Value to set when the event arrives (else the measurement value is used)
  std::optional<nlohmann::json> constant;

  /// value = measurement * factor + offset
  double factor = 1.0;
  double offset = 0.0;
};

/// Aggregation of another variable over a period
struct Aggregate {
  std::string sourceName;
  size_t sourceIndex   = 0;
  AggFunction function = AggFunction::Mean;
  int64_t periodSec    = 3600;

  // The current period (UTC seconds, periods are aligned to multiples of
  // the period length counted from 1970-01-01 00:00:00 UTC)
  bool started        = false;
  int64_t periodStart = 0;

  // Running statistics of the current period
  uint64_t count = 0;
  double mean    = 0; ///< Welford running mean
  double m2      = 0; ///< Welford sum of squared differences
  double sum     = 0;
  double min     = 0;
  double max     = 0;
  std::vector<double> samples; ///< Only kept for the median

  void clear();
  void add(double value);
  double result() const;
};

struct Variable {
  std::string name;
  std::string description;
  std::string unit; ///< Free text unit, only used in the MDF
  VarValue value;
  VarValue defaultValue;
  uint32_t offset  = 0; ///< First (MSB) register in the register space
  bool writable    = false;
  bool persistent  = false;
  std::vector<EventSource> sources;
  std::optional<Aggregate> aggregate;
  std::vector<size_t> dependents; ///< Aggregate variables fed by this one
  uint64_t updates   = 0;         ///< Number of updates since start
  int64_t lastUpdate = 0;         ///< UTC seconds of the last update, 0 = never
  int64_t lastChange = 0;         ///< UTC seconds of the last update that changed the value, 0 = never
  bool created       = false;     ///< Created at runtime (can be deleted)
  bool deleted       = false;     ///< Deleted (the slot is kept so indexes stay valid)

  size_t size() const { return value.size(); }
};

/// Information about the node exposed in the standard registers and MDF
struct NodeInfo {
  uint8_t guid[16]          = { 0 };
  std::string name          = "vscpl2drv-variable";
  std::string mdfUrl;       ///< Max 32 characters, empty for the embedded MDF
  uint32_t manufacturerId   = 0;
  uint32_t subDeviceId      = 0;
  uint8_t firmwareMajor     = 0;
  uint8_t firmwareMinor     = 0;
  uint8_t firmwareSubMinor  = 0;
  std::string version;      ///< Version text for the MDF
};

/*!
  Called after a variable is updated (from an event, a register write, a
  client, an aggregation period or a node reset). changed is false if the
  update gave the same value as before. The store lock is held during the
  call: the listener must not call the store.
*/
using ChangeListener = std::function<void(const Variable &var, bool changed)>;

/*!
  Called after a variable is created (created true) or deleted (false) at
  runtime. The store lock is held during the call: the listener must not
  call the store.
*/
using StructureListener = std::function<void(const Variable &var, bool created)>;

class VariableStore {

public:
  VariableStore() = default;

  /// Set (or with nullptr remove) the change listener
  void setChangeListener(ChangeListener listener);

  /// Set (or with nullptr remove) the create/delete listener
  void setStructureListener(StructureListener listener);

  /*!
    Set up the variables from the "variables" array of the configuration
    and the register layout ("register-base").
    @param config The driver configuration (JSON object)
    @param err Set to a description when configuration fails
    @return true on success
  */
  bool configure(const nlohmann::json &config, std::string &err);

  void setNodeInfo(const NodeInfo &info);
  NodeInfo nodeInfo() const;

  size_t size() const;

  /// Copy of a variable (empty if there is no variable with that name)
  std::optional<Variable> get(const std::string &name) const;

  /// Names of all variables in configuration order
  std::vector<std::string> names() const;

  /*!
    Set a variable from JSON as if it had been updated (aggregates that
    use it get a sample).
    @return false if there is no such variable or the value is invalid
  */
  bool setValue(const std::string &name, const nlohmann::json &value, int64_t now);

  /*!
    Set a variable from JSON on behalf of a client (the websocket
    interface): only variables with access "rw" can be set.
  */
  SetResult setValueChecked(const std::string &name, const nlohmann::json &value, int64_t now);

  /*!
    Create a variable at runtime. It is writable ("rw"), has no event
    source and is placed after the last variable in register space. A
    persistent one is saved with its definition and created again when the
    driver starts; the others are gone after a restart.
    @param spec What to create
    @param now UTC seconds
    @return CreateResult::Ok or why it failed
  */
  CreateResult create(const VariableSpec &spec, int64_t now);

  /*!
    Delete a variable that was created at runtime. Variables of the
    configuration can not be deleted.
  */
  RemoveResult remove(const std::string &name);

  /*!
    Update the variables that take their value from this event.
    @param pev The event
    @param now UTC seconds
    @return number of variables that were updated
  */
  size_t handleEvent(const vscpEvent *pev, int64_t now);

  /*!
    Read registers.
    @param address First register
    @param count Number of registers (is limited to MAX_REGISTER_READ)
    @return The register content, unimplemented registers read as zero
  */
  std::vector<uint8_t> readRegisters(uint32_t address, uint16_t count);

  /*!
    Write registers. Writes to read only registers and to registers that
    are not implemented are ignored. A variable is updated when all its
    written bytes have been applied, so write all bytes of a multi byte
    variable in one write.
    @param address First register
    @param data Data to write
    @param now UTC seconds
  */
  void writeRegisters(uint32_t address, const std::vector<uint8_t> &data, int64_t now);

  /// Finish aggregation periods that have ended
  void tick(int64_t now);

  /// Set all variables to their default values and restart aggregation
  void resetToDefaults(int64_t now);

  /*!
    Load persistent variables (and the user id) from a file
    @return true if the file was read, false if it is missing or invalid
  */
  bool load(const std::string &path, std::string &err);

  /*!
    Save persistent variables (and the user id) to a file. The file is
    written to a temporary file first and renamed.
    @return true on success
  */
  bool save(const std::string &path, std::string &err) const;

  /// The MDF (XML) describing the node and its variables
  std::string mdf() const;

  /// Class/type pairs of the events the variables listen to (type 0 = all)
  std::vector<std::pair<uint16_t, uint16_t>> eventInterest() const;

  /// Increase the error counter (standard register 0x83)
  void countError();

  /// Last address used by a variable + 1 (0 if there are no variables)
  uint32_t registerEnd() const;

private:
  bool sourceMatches(const EventSource &src, const vscpEvent *pev) const;
  void commit(size_t index, const VarValue &newValue, int64_t now);
  void startPeriod(Aggregate &agg, int64_t now);
  uint8_t readStdRegister(uint32_t address) const;
  void writeStdRegister(uint32_t address, uint8_t value, int64_t now);
  void resetToDefaultsLocked(int64_t now);
  CreateResult createLocked(const VariableSpec &spec, int64_t now);

  mutable std::mutex m_mutex;

  ChangeListener m_listener;
  StructureListener m_structureListener;

  std::vector<Variable> m_vars;
  std::map<std::string, size_t> m_byName;
  std::map<uint32_t, size_t> m_byOffset; ///< First register -> variable

  NodeInfo m_node;
  uint8_t m_userId[5]     = { 0 };
  uint8_t m_errorCounter  = 0;
  uint16_t m_pageSelect   = 0;
  int64_t m_resetArmedAt  = -1; ///< Time 0x55 was written to the reset register
};

} // namespace vscpvar

#endif
