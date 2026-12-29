// test_varstore.cpp
//
// Unit tests of the variable types and the variable store.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
// <info@vscp.org>
//

#include "users.h"
#include "varstore.h"
#include "vartype.h"
#include "wsapi.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <vscp-class.h>
#include <vscp-type.h>

using json = nlohmann::json;
using namespace vscpvar;

static int g_failed = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    g_checks++;                                                                                                        \
    if (!(cond)) {                                                                                                     \
      g_failed++;                                                                                                      \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                         \
    }                                                                                                                  \
  } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

// A Level I measurement event with normalized integer data coding
// (data coding byte: 0b100 format, unit, sensor index), value = mantissa * 10^exp
static vscpEvent *
makeMeasurement(uint16_t vclass, uint16_t vtype, uint8_t sensorIndex, uint8_t unit, int16_t mantissa, int8_t exp)
{
  vscpEvent *pev = new vscpEvent;
  memset(pev, 0, sizeof(vscpEvent));
  pev->vscp_class = vclass;
  pev->vscp_type  = vtype;
  pev->sizeData   = 4;
  pev->pdata      = new uint8_t[4];
  pev->pdata[0]   = static_cast<uint8_t>(0x80 | ((unit & 3) << 3) | (sensorIndex & 7)); // normalized integer
  pev->pdata[1]   = static_cast<uint8_t>((exp < 0) ? (0x80 | -exp) : exp); // bit 7: decimal point left
  pev->pdata[2]   = static_cast<uint8_t>((mantissa >> 8) & 0xff);
  pev->pdata[3]   = static_cast<uint8_t>(mantissa & 0xff);
  return pev;
}

static vscpEvent *
makeEvent(uint16_t vclass, uint16_t vtype, std::vector<uint8_t> data)
{
  vscpEvent *pev = new vscpEvent;
  memset(pev, 0, sizeof(vscpEvent));
  pev->vscp_class = vclass;
  pev->vscp_type  = vtype;
  pev->sizeData   = static_cast<uint16_t>(data.size());
  pev->pdata      = nullptr;
  if (!data.empty()) {
    pev->pdata = new uint8_t[data.size()];
    memcpy(pev->pdata, data.data(), data.size());
  }
  return pev;
}

static void
freeEvent(vscpEvent *pev)
{
  delete[] pev->pdata;
  delete pev;
}

static void
testTypes()
{
  VarType t;
  CHECK(parseVarType("int16_t", t) && (VarType::Int16 == t));
  CHECK(parseVarType("ULONG", t) && (VarType::UInt32 == t));
  CHECK(parseVarType("boolean", t) && (VarType::Bool == t));
  CHECK(parseVarType("string", t) && (VarType::String == t));
  CHECK(!parseVarType("datetime", t));

  VarValue i16(VarType::Int16);
  i16.setDouble(-2.6);
  CHECK(-3 == i16.toInt64());
  CHECK((0xff == i16.bytes()[0]) && (0xfd == i16.bytes()[1])); // MSB first

  i16.setDouble(1e9); // clamped
  CHECK(32767 == i16.toInt64());

  VarValue u8(VarType::UInt8);
  u8.setDouble(-5);
  CHECK(0 == u8.toInt64());
  u8.setDouble(300);
  CHECK(255 == u8.toInt64());

  VarValue f(VarType::Float);
  f.setDouble(1.5);
  CHECK((0x3f == f.bytes()[0]) && (0xc0 == f.bytes()[1]) && (0 == f.bytes()[2]) && (0 == f.bytes()[3]));
  CHECK(!f.setDouble(NAN));
  CHECK_NEAR(f.toDouble(), 1.5, 1e-9);

  VarValue d(VarType::Double);
  d.setDouble(-0.1);
  CHECK_NEAR(d.toDouble(), -0.1, 1e-15);

  VarValue u64(VarType::UInt64);
  CHECK(u64.setJson(json(18446744073709551615ULL)));
  CHECK(18446744073709551615ULL == u64.toUInt64());
  CHECK(u64.setJson("0x10"));
  CHECK(16 == u64.toUInt64());

  VarValue i64(VarType::Int64);
  CHECK(i64.setJson("-9223372036854775807"));
  CHECK(-9223372036854775807LL == i64.toInt64());

  VarValue b(VarType::Bool);
  CHECK(b.setJson(true) && b.toBool());
  b.setByte(0, 0x10);
  CHECK(1 == b.bytes()[0]);
  CHECK(json(true) == b.toJson());
  CHECK(!b.setJson("maybe"));
}

static json
baseConfig()
{
  return json::parse(R"({
    "variables": [
      { "name": "temp", "type": "float", "persistent": true, "default": 20.5,
        "source": { "class": 10, "type": 6, "sensor-index": 1 } },
      { "name": "counter", "type": "uint32_t", "access": "rw" },
      { "name": "on", "type": "bool",
        "source": [ { "class": 20, "type": 3, "zone": 1, "value": true },
                    { "class": 20, "type": 4, "zone": 1, "value": false } ] },
      { "name": "temp_mean", "type": "double", "aggregate": { "variable": "temp", "function": "mean", "period": "1m" } },
      { "name": "temp_median", "type": "double", "aggregate": { "variable": "temp", "function": "median", "period": 60 } },
      { "name": "temp_sd", "type": "double", "aggregate": { "variable": "temp", "function": "stddev", "period": 60 } },
      { "name": "temp_max_of_mean", "type": "double", "aggregate": { "variable": "temp_mean", "function": "max", "period": "2m" } },
      { "name": "big", "type": "int64_t", "offset": "0x100", "access": "rw", "default": -2 }
    ]
  })");
}

static void
testLayout()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));
  if (!err.empty()) {
    fprintf(stderr, "configure: %s\n", err.c_str());
  }

  CHECK(0 == store.get("temp")->offset);
  CHECK(4 == store.get("counter")->offset);
  CHECK(8 == store.get("on")->offset);
  CHECK(9 == store.get("temp_mean")->offset);
  CHECK(0x100 == store.get("big")->offset);
  CHECK(0x108 == store.registerEnd());

  // Default value in register space, MSB first (20.5f = 0x41A40000)
  std::vector<uint8_t> r = store.readRegisters(0, 4);
  CHECK((0x41 == r[0]) && (0xA4 == r[1]) && (0 == r[2]) && (0 == r[3]));

  // Errors
  json bad = baseConfig();
  bad["variables"].push_back({ { "name", "x" }, { "type", "uint8_t" }, { "offset", 2 } });
  CHECK(!store.configure(bad, err)); // overlaps temp

  bad = baseConfig();
  bad["variables"].push_back({ { "name", "temp" }, { "type", "uint8_t" } });
  CHECK(!store.configure(bad, err)); // duplicate name

  bad = json::parse(R"({ "variables": [ { "name": "a", "type": "double", "aggregate": { "variable": "b", "function": "mean", "period": 10 } },
                                         { "name": "b", "type": "double", "aggregate": { "variable": "a", "function": "mean", "period": 10 } } ] })");
  CHECK(!store.configure(bad, err)); // loop

  bad = json::parse(R"({ "variables": [ { "name": "a", "type": "double", "offset": "0xFFFFFFFC" } ] })");
  CHECK(!store.configure(bad, err)); // standard register area
}

static void
testEvents()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));

  // Temperature, sensor index 1: 2345 * 10^-2 = 23.45
  vscpEvent *pev = makeMeasurement(VSCP_CLASS1_MEASUREMENT, VSCP_TYPE_MEASUREMENT_TEMPERATURE, 1, 0, 2345, -2);
  CHECK(1 == store.handleEvent(pev, 1000));
  CHECK_NEAR(store.get("temp")->value.toDouble(), 23.45, 1e-5);
  freeEvent(pev);

  // Other sensor index does not match
  pev = makeMeasurement(VSCP_CLASS1_MEASUREMENT, VSCP_TYPE_MEASUREMENT_TEMPERATURE, 2, 0, 100, 0);
  CHECK(0 == store.handleEvent(pev, 1001));
  CHECK_NEAR(store.get("temp")->value.toDouble(), 23.45, 1e-5);
  freeEvent(pev);

  // ON / OFF events with zone 1 set the bool
  pev = makeEvent(VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { 0, 1, 0 });
  CHECK(1 == store.handleEvent(pev, 1002));
  CHECK(store.get("on")->value.toBool());
  freeEvent(pev);

  pev = makeEvent(VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_OFF, { 0, 2, 0 }); // zone 2
  CHECK(0 == store.handleEvent(pev, 1003));
  CHECK(store.get("on")->value.toBool());
  freeEvent(pev);

  pev = makeEvent(VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_OFF, { 0, 1, 0 });
  CHECK(1 == store.handleEvent(pev, 1004));
  CHECK(!store.get("on")->value.toBool());
  freeEvent(pev);

  // Event interest
  auto interest = store.eventInterest();
  CHECK(3 == interest.size());
}

static void
testGuidFilter()
{
  VariableStore store;
  std::string err;
  json cfg = json::parse(R"({ "variables": [ { "name": "v", "type": "double",
     "source": { "class": 1060, "type": 6, "guid": "FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:*:*", "factor": 2, "offset": 1 } } ] })");
  CHECK(store.configure(cfg, err));

  // CLASS2.MEASUREMENT_FLOAT: index, zone, subzone, unit, double MSB first
  double value = 10.25;
  uint64_t raw;
  memcpy(&raw, &value, 8);
  std::vector<uint8_t> data = { 0, 0, 0, 0 };
  for (int i = 7; i >= 0; i--) {
    data.push_back((raw >> (8 * i)) & 0xff);
  }
  vscpEvent *pev = makeEvent(VSCP_CLASS2_MEASUREMENT_FLOAT, VSCP_TYPE_MEASUREMENT_TEMPERATURE, data);
  const uint8_t guid[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
  memcpy(pev->GUID, guid, 16);
  CHECK(1 == store.handleEvent(pev, 1));
  CHECK_NEAR(store.get("v")->value.toDouble(), 21.5, 1e-12);

  pev->GUID[13] = 1;
  CHECK(0 == store.handleEvent(pev, 2));
  freeEvent(pev);
}

static void
testRegisters()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));

  NodeInfo info;
  for (int i = 0; i < 16; i++) {
    info.guid[i] = static_cast<uint8_t>(i);
  }
  info.mdfUrl        = "example.com/v.xml";
  info.firmwareMajor = 26;
  store.setNodeInfo(info);

  // Write a writable uint32 in one write
  store.writeRegisters(4, { 0x01, 0x02, 0x03, 0x04 }, 10);
  CHECK(0x01020304 == store.get("counter")->value.toUInt64());

  // Writes to read only variables are ignored
  store.writeRegisters(0, { 0, 0, 0, 0 }, 10);
  CHECK_NEAR(store.get("temp")->value.toDouble(), 20.5, 1e-6);

  // Int64 default -2
  std::vector<uint8_t> r = store.readRegisters(0x100, 8);
  CHECK((0xff == r[0]) && (0xfe == r[7]));

  // Unimplemented registers read zero
  r = store.readRegisters(0x50, 4);
  CHECK((0 == r[0]) && (0 == r[3]));

  // Standard registers
  r = store.readRegisters(STD_REG_LEVEL1_BASE + 0xD0, 16);
  CHECK((0 == r[0]) && (15 == r[15]));
  r = store.readRegisters(STD_REG_LEVEL1_BASE + 0xE0, 3);
  CHECK(('e' == r[0]) && ('x' == r[1]));
  r = store.readRegisters(STD_REG_LEVEL1_BASE + 0x94, 1);
  CHECK(26 == r[0]);
  r = store.readRegisters(STD_REG_AREA_START, 2);
  CHECK((0x02 == r[0]) && (0x00 == r[1]));

  // User id is writable
  store.writeRegisters(STD_REG_LEVEL1_BASE + 0x84, { 9, 8, 7, 6, 5 }, 10);
  r = store.readRegisters(STD_REG_LEVEL1_BASE + 0x84, 5);
  CHECK((9 == r[0]) && (5 == r[4]));

  // Max read size
  CHECK(MAX_REGISTER_READ == store.readRegisters(0, 1000).size());

  // Node reset: 0x55 then 0xAA restores defaults
  store.writeRegisters(STD_REG_LEVEL1_BASE + 0xA2, { 0x55 }, 11);
  store.writeRegisters(STD_REG_LEVEL1_BASE + 0xA2, { 0xAA }, 11);
  CHECK(0 == store.get("counter")->value.toUInt64());
  r = store.readRegisters(STD_REG_LEVEL1_BASE + 0x84, 1);
  CHECK(0 == r[0]);
}

static void
testAggregation()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));

  // Period 0-59: samples 1, 2, 3, 10
  store.tick(0); // starts the periods
  CHECK(store.setValue("temp", 1.0, 5));
  CHECK(store.setValue("temp", 2.0, 10));
  CHECK(store.setValue("temp", 3.0, 20));
  CHECK(store.setValue("temp", 10.0, 59));
  store.tick(59);
  CHECK_NEAR(store.get("temp_mean")->value.toDouble(), 0.0, 1e-12); // not done yet

  store.tick(60);
  CHECK_NEAR(store.get("temp_mean")->value.toDouble(), 4.0, 1e-9);
  CHECK_NEAR(store.get("temp_median")->value.toDouble(), 2.5, 1e-9);
  CHECK_NEAR(store.get("temp_sd")->value.toDouble(), std::sqrt(((9.0 + 4.0 + 1.0 + 36.0) / 3.0)), 1e-9);

  // Period 60-119: one sample of 8 -> mean 8, stddev 0
  CHECK(store.setValue("temp", 8.0, 70));
  store.tick(120);
  CHECK_NEAR(store.get("temp_mean")->value.toDouble(), 8.0, 1e-9);
  CHECK_NEAR(store.get("temp_sd")->value.toDouble(), 0.0, 1e-12);

  // The 2 minute max of the 1 minute means (periods 0-119): max(4, 8) = 8,
  // done at the same tick as the second mean
  CHECK_NEAR(store.get("temp_max_of_mean")->value.toDouble(), 8.0, 1e-9);

  // An empty period leaves the value
  store.tick(180);
  CHECK_NEAR(store.get("temp_mean")->value.toDouble(), 8.0, 1e-9);

  // A sample after a missed tick finishes the old period first
  CHECK(store.setValue("temp", 2.0, 190));  // period 180-239
  CHECK(store.setValue("temp", 6.0, 250));  // period 240-299, closes 180-239
  CHECK_NEAR(store.get("temp_mean")->value.toDouble(), 2.0, 1e-9);
}

static void
testPersistence()
{
  std::string path = (std::filesystem::temp_directory_path() / "vscpl2drv-variable-test" / "vars.json").string();
  std::filesystem::remove(path);

  {
    VariableStore store;
    std::string err;
    CHECK(store.configure(baseConfig(), err));
    CHECK(store.setValue("temp", 12.25, 1));
    CHECK(store.setValue("counter", 77, 1)); // not persistent
    store.writeRegisters(STD_REG_LEVEL1_BASE + 0x84, { 1, 2, 3, 4, 5 }, 1);
    CHECK(store.save(path, err));
  }

  {
    VariableStore store;
    std::string err;
    CHECK(store.configure(baseConfig(), err));
    CHECK(store.load(path, err));
    CHECK_NEAR(store.get("temp")->value.toDouble(), 12.25, 1e-6);
    CHECK(0 == store.get("counter")->value.toUInt64());
    std::vector<uint8_t> r = store.readRegisters(STD_REG_LEVEL1_BASE + 0x84, 5);
    CHECK((1 == r[0]) && (5 == r[4]));
  }

  {
    VariableStore store;
    std::string err;
    CHECK(store.configure(baseConfig(), err));
    CHECK(!store.load(path + ".missing", err));
    CHECK_NEAR(store.get("temp")->value.toDouble(), 20.5, 1e-6);
  }

  std::filesystem::remove_all(std::filesystem::path(path).parent_path());
}

static void
testMdf()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));
  std::string mdf = store.mdf();
  CHECK(std::string::npos != mdf.find("<level>2</level>"));
  CHECK(std::string::npos != mdf.find("<remotevar name=\"temp\" type=\"float\""));
  CHECK(std::string::npos != mdf.find("<remotevar name=\"big\" type=\"int64_t\" default=\"-2\" page=\"0\" offset=\"256\""));
  CHECK(std::string::npos != mdf.find("mean of temp over 60 s."));
}

static void
testWsApi()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));

  json r = json::parse(handleWsRequest(store, R"({"id":7,"cmd":"get","name":"temp"})", 100));
  CHECK(r["ok"] == true);
  CHECK(r["id"] == 7);
  CHECK(r["variable"]["type"] == "float");
  CHECK_NEAR(r["variable"]["value"].get<double>(), 20.5, 1e-6);
  CHECK(r["variable"]["access"] == "r");
  CHECK(r["variable"]["updated"].is_null());

  // Set a writable variable
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"counter","value":42})", 100));
  CHECK(r["ok"] == true);
  CHECK(r["variable"]["value"] == 42);
  CHECK(r["variable"]["updated"] == 100);
  CHECK(42 == store.get("counter")->value.toUInt64());

  // The register space sees it too
  std::vector<uint8_t> regs = store.readRegisters(4, 4);
  CHECK((0 == regs[0]) && (42 == regs[3]));

  // Read only, unknown, invalid value
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"temp","value":1})", 100));
  CHECK((r["ok"] == false) && (std::string::npos != r["error"].get<std::string>().find("read only")));
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"nope","value":1})", 100));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"counter","value":"abc"})", 100));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"counter"})", 100));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, R"({"cmd":"get"})", 100));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, R"({"cmd":"reboot"})", 100));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, "not json", 100));
  CHECK((r["ok"] == false) && !r.contains("id"));

  // A 64-bit value goes through exactly
  r = json::parse(handleWsRequest(store, R"({"cmd":"set","name":"big","value":-9223372036854775807})", 100));
  CHECK(r["variable"]["value"] == -9223372036854775807LL);

  // List and MDF
  r = json::parse(handleWsRequest(store, R"({"cmd":"list"})", 100));
  CHECK(r["variables"].size() == store.size());
  CHECK(r["variables"][3]["aggregate"]["function"] == "mean");
  r = json::parse(handleWsRequest(store, R"({"cmd":"mdf"})", 100));
  CHECK(std::string::npos != r["mdf"].get<std::string>().find("<remotevars>"));
}

static void
testSubscribe()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));

  // The store tells the listener about every update
  std::vector<std::pair<std::string, bool>> seen;
  store.setChangeListener([&seen](const Variable &v, bool changed) { seen.emplace_back(v.name, changed); });
  CHECK(store.setValue("counter", 5, 1));
  CHECK(store.setValue("counter", 5, 2)); // same value
  store.writeRegisters(4, { 0, 0, 0, 6 }, 3);
  CHECK(3 == seen.size());
  CHECK((seen[0].first == "counter") && seen[0].second);
  CHECK(!seen[1].second);
  CHECK(seen[2].second);

  // An aggregation result is an update too (temp + temp_mean, temp_median, ...)
  seen.clear();
  store.tick(0);
  CHECK(store.setValue("temp", 3.0, 10));
  store.tick(60);
  bool sawMean = false;
  for (const auto &s : seen) {
    sawMean = sawMean || (s.first == "temp_mean");
  }
  CHECK(sawMean);

  // A node reset reports the variables it changes
  seen.clear();
  store.writeRegisters(STD_REG_LEVEL1_BASE + 0xA2, { 0x55 }, 70);
  store.writeRegisters(STD_REG_LEVEL1_BASE + 0xA2, { 0xAA }, 70);
  bool sawCounter = false;
  for (const auto &s : seen) {
    sawCounter = sawCounter || ((s.first == "counter") && s.second);
  }
  CHECK(sawCounter);
  store.setChangeListener(nullptr);

  // Sessions
  WsSession session;
  CHECK(!session.subscribed());

  json r = json::parse(handleWsRequest(store, session, R"({"id":1,"cmd":"subscribe","names":["counter","temp"]})", 1));
  CHECK(r["ok"] == true);
  CHECK(r["id"] == 1);
  CHECK(r["subscribed"] == json({ "counter", "temp" }));
  CHECK(r["mode"] == "change");
  CHECK(2 == r["variables"].size()); // current values
  CHECK(session.wants("counter", true));
  CHECK(!session.wants("counter", false));
  CHECK(!session.wants("on", true));

  r = json::parse(handleWsRequest(store, session, R"({"cmd":"subscribe","name":"on","mode":"update"})", 1));
  CHECK(r["subscribed"] == json({ "counter", "on", "temp" }));
  CHECK(session.wants("counter", false)); // mode is per session

  // Unknown name: nothing changes
  r = json::parse(handleWsRequest(store, session, R"({"cmd":"subscribe","names":["on","nope"]})", 1));
  CHECK(r["ok"] == false);
  CHECK(3 == session.names.size());
  r = json::parse(handleWsRequest(store, session, R"({"cmd":"subscribe","mode":"sometimes"})", 1));
  CHECK(r["ok"] == false);

  r = json::parse(handleWsRequest(store, session, R"({"cmd":"unsubscribe","names":["counter"]})", 1));
  CHECK(r["subscribed"] == json({ "on", "temp" }));
  CHECK(!session.wants("counter", true));

  // All variables
  r = json::parse(handleWsRequest(store, session, R"({"cmd":"subscribe"})", 1));
  CHECK(r["subscribed"] == "*");
  CHECK(store.size() == r["variables"].size());
  CHECK(session.wants("big", true));
  r = json::parse(handleWsRequest(store, session, R"({"cmd":"unsubscribe","name":"big"})", 1));
  CHECK(r["ok"] == false);
  r = json::parse(handleWsRequest(store, session, R"({"cmd":"unsubscribe"})", 1));
  CHECK(r["ok"] == true);
  CHECK(!session.subscribed());

  // Pushed message
  json n = json::parse(updateNotification(variableToJson(*store.get("counter")), true));
  CHECK(n["event"] == "update");
  CHECK(n["changed"] == true);
  CHECK(n["variable"]["name"] == "counter");
}


///////////////////////////////////////////////////////////////////////////////
//          String, date and time (the remote variable types of the MDF)
///////////////////////////////////////////////////////////////////////////////

static void
testTextTypes()
{
  VarType t;
  CHECK(parseVarType("date", t) && (VarType::Date == t));
  CHECK(parseVarType("TIME", t) && (VarType::Time == t));
  CHECK(!varTypeIsNumeric(VarType::String) && varTypeIsNumeric(VarType::Bool));

  VarValue s(VarType::String, 8);
  CHECK(8 == s.size());
  CHECK(s.setJson("hello"));
  CHECK("hello" == s.toString());
  CHECK(json("hello") == s.toJson());
  CHECK(('h' == s.bytes()[0]) && (0 == s.bytes()[5]) && (0 == s.bytes()[7])); // NUL padded
  CHECK(!s.setJson("too long text"));
  CHECK("hello" == s.toString()); // unchanged
  CHECK(s.setJson(12));
  CHECK("12" == s.toString());
  CHECK(s.setJson(true) && ("true" == s.toString()));
  CHECK(!s.setJson(nullptr));
  CHECK(VarValue(VarType::String, 0).size() == 1);
  CHECK(VarValue(VarType::String, 100000).size() == STRING_MAX_SIZE);

  VarValue d(VarType::Date);
  CHECK(4 == d.size());
  CHECK("" == d.toString()); // all zero
  CHECK(d.setJson("2026-12-29"));
  CHECK((0x07 == d.bytes()[0]) && (0xEA == d.bytes()[1]) && (12 == d.bytes()[2]) && (29 == d.bytes()[3]));
  CHECK("2026-12-29" == d.toString());
  CHECK(!d.setJson("2026-02-30"));
  CHECK(!d.setJson("2026-13-01"));
  CHECK(!d.setJson("2026-1-01"));
  CHECK(!d.setJson(20261229));
  CHECK(d.setJson("2024-02-29")); // leap year
  CHECK(!d.setJson("2023-02-29"));
  CHECK(d.setJson("") && ("" == d.toString()));
  CHECK(0.0 == d.toDouble());

  VarValue tm(VarType::Time);
  CHECK(3 == tm.size());
  CHECK(tm.setJson("23:59:58") && ("23:59:58" == tm.toString()));
  CHECK(tm.setJson("07:05") && ("07:05:00" == tm.toString()));
  CHECK(!tm.setJson("24:00:00"));
  CHECK(!tm.setJson("12:60"));

  // In the configuration
  json cfg = json::parse(R"({
    "variables": [
      { "name": "label", "type": "string", "size": 10, "access": "rw", "default": "start" },
      { "name": "day", "type": "date", "access": "rw", "default": "2026-01-02" },
      { "name": "at", "type": "time", "access": "rw" },
      { "name": "mode", "type": "string", "source": { "class": 20, "type": 3, "value": "on" } },
      { "name": "n", "type": "int8_t" }
    ]
  })");
  VariableStore store;
  std::string err;
  CHECK(store.configure(cfg, err));
  CHECK(0 == store.get("label")->offset);
  CHECK(10 == store.get("day")->offset); // after the 10 string bytes
  CHECK(14 == store.get("at")->offset);
  CHECK(17 == store.get("mode")->offset);
  CHECK("start" == store.get("label")->value.toString());
  CHECK("2026-01-02" == store.get("day")->value.toString());

  // Registers: the string bytes, MSB first for the date
  std::vector<uint8_t> regs = store.readRegisters(0, 14);
  CHECK(('s' == regs[0]) && (0 == regs[5]));
  CHECK((0x07 == regs[10]) && (0xEA == regs[11]) && (1 == regs[12]) && (2 == regs[13]));

  // A constant source sets the string
  vscpEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.vscp_class = 20;
  ev.vscp_type  = 3;
  CHECK(1 == store.handleEvent(&ev, 50));
  CHECK("on" == store.get("mode")->value.toString());

  std::string mdf = store.mdf();
  CHECK(std::string::npos != mdf.find("<remotevar name=\"label\" type=\"string\" default=\"start\" page=\"0\" offset=\"0\" size=\"10\""));
  CHECK(std::string::npos != mdf.find("<remotevar name=\"day\" type=\"date\""));

  // Not allowed for non-numeric types
  const char *bad[] = {
    R"({"variables":[{"name":"s","type":"string","source":{"class":10,"type":6}}]})",
    R"({"variables":[{"name":"s","type":"string"},{"name":"a","type":"double","aggregate":{"variable":"s","function":"mean","period":60}}]})",
    R"({"variables":[{"name":"d","type":"double"},{"name":"a","type":"date","aggregate":{"variable":"d","function":"mean","period":60}}]})",
    R"({"variables":[{"name":"s","type":"string","size":0}]})",
    R"({"variables":[{"name":"s","type":"string","size":2000}]})",
    R"({"variables":[{"name":"i","type":"int16_t","size":4}]})",
    R"({"variables":[{"name":"s","type":"string","size":3,"default":"four"}]})",
  };
  for (const char *b : bad) {
    VariableStore st;
    std::string e;
    bool ok = st.configure(json::parse(b), e);
    CHECK(!ok);
    if (ok) {
      fprintf(stderr, "  accepted: %s\n", b);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
//                      Variables created at runtime
///////////////////////////////////////////////////////////////////////////////

static void
testCreateDelete()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(json::parse(R"({"variables":[{"name":"a","type":"uint16_t"}]})"), err));

  std::vector<std::string> events;
  store.setStructureListener(
    [&events](const Variable &v, bool created) { events.push_back((created ? "+" : "-") + v.name); });

  VariableSpec spec;
  spec.name       = "note";
  spec.type       = VarType::String;
  spec.stringSize = 16;
  spec.persistent = true;
  spec.value      = json("hi");
  CHECK(CreateResult::Ok == store.create(spec, 1000));
  auto v = store.get("note");
  CHECK(v && v->created && v->writable && v->persistent);
  CHECK(2 == v->offset); // after a
  CHECK(16 == v->size());
  CHECK("hi" == v->value.toString());
  CHECK(1000 == v->lastChange);
  CHECK(CreateResult::Exists == store.create(spec, 1000));
  CHECK(CreateResult::Exists == store.create(VariableSpec{ "a" }, 1000));

  VariableSpec bad;
  bad.name = "bad name";
  CHECK(CreateResult::InvalidName == store.create(bad, 1000));
  bad.name  = "x";
  bad.type  = VarType::Date;
  bad.value = json("2026-99-01");
  CHECK(CreateResult::InvalidValue == store.create(bad, 1000));

  VariableSpec d;
  d.name = "count";
  CHECK(CreateResult::Ok == store.create(d, 1001));
  CHECK(18 == store.get("count")->offset);
  CHECK(VarType::Double == store.get("count")->value.type());
  CHECK(0 == store.get("count")->lastChange); // no value given
  CHECK(3 == store.size());

  // Register writes reach created variables (they are writable)
  store.writeRegisters(18, { 0x40, 0x45, 0, 0, 0, 0, 0, 0 }, 1002);
  CHECK_NEAR(42.0, store.get("count")->value.toDouble(), 1e-9);

  // Change time follows changes only
  CHECK(store.setValue("count", 42, 1003));
  CHECK(1002 == store.get("count")->lastChange);
  CHECK(1003 == store.get("count")->lastUpdate);

  CHECK(RemoveResult::Configured == store.remove("a"));
  CHECK(RemoveResult::NoSuchVariable == store.remove("nope"));
  CHECK(RemoveResult::Ok == store.remove("count"));
  CHECK(!store.get("count"));
  CHECK(2 == store.size());
  CHECK(2 == store.names().size());
  CHECK(std::string::npos == store.mdf().find("\"count\""));
  CHECK(0 == store.readRegisters(18, 1)[0]); // gone from register space

  CHECK((std::vector<std::string>{ "+note", "+count", "-count" }) == events);

  // The deleted slot keeps the indexes of the others; a new variable goes after the last
  VariableSpec e;
  e.name = "count";
  CHECK(CreateResult::Ok == store.create(e, 1004));
  CHECK(18 == store.get("count")->offset);

  // Persistent created variables come back after a restart, the others not
  std::string path = (std::filesystem::temp_directory_path() / "vscpl2drv-variable-created.json").string();
  CHECK(store.save(path, err));
  VariableStore again;
  CHECK(again.configure(json::parse(R"({"variables":[{"name":"a","type":"uint16_t"}]})"), err));
  CHECK(again.load(path, err));
  auto n = again.get("note");
  CHECK(n && n->created && n->persistent && (16 == n->size()) && ("hi" == n->value.toString()));
  CHECK(!again.get("count"));
  CHECK(RemoveResult::Ok == again.remove("note"));
  std::filesystem::remove(path);
}

///////////////////////////////////////////////////////////////////////////////
//                                Users
///////////////////////////////////////////////////////////////////////////////

static const char *USERS = R"({
  "users": [
    { "name": "admin", "password": "2d1e4f91dae49cd08eaba2293e422273", "rights": "admin" },
    { "name": "user", "password": "8c3088f1b27432344f14d82033749797", "rights": "user" },
    { "name": "writer", "password": "WRITERHASH", "rights": ["user", "variable-write"] },
    { "name": "local", "password": "LOCALHASH", "rights": "tcp/variable-create",
      "remotes": ["+127.0.0.0/8", "-127.0.0.13", "+::1"] },
    { "name": "events", "password": "EVENTSHASH", "rights": "send-events/receive-events" }
  ]
})";

static UserList
testUsersList()
{
  std::string text = USERS;
  auto put = [&text](const std::string &key, const std::string &user) {
    text.replace(text.find(key), key.size(), passwordHash(user, "secret"));
  };
  put("WRITERHASH", "writer");
  put("LOCALHASH", "local");
  put("EVENTSHASH", "events");
  UserList users;
  std::string err;
  CHECK(users.loadJson(json::parse(text), err));
  return users;
}

static void
testUsers()
{
  // The hashes of the sample users file of the VSCP server drivers
  CHECK("2d1e4f91dae49cd08eaba2293e422273" == passwordHash("admin", "secret"));
  CHECK("8c3088f1b27432344f14d82033749797" == passwordHash("user", "secret"));

  CHECK(Access::Create == accessFromRights(parseRights(json("admin"))));
  CHECK(Access::Read == accessFromRights(parseRights(json("user"))));
  CHECK(Access::Write == accessFromRights(parseRights(json("user/variable-write"))));
  CHECK(Access::Write == accessFromRights(parseRights(json("user,variable-write"))));
  CHECK(Access::None == accessFromRights(parseRights(json("tcp/send-events"))));
  CHECK(Access::Create == accessFromRights(parseRights(json("0x400"))));
  CHECK(Access::Read == accessFromRights(parseRights(json::array({ "receive-events", "variable-read" }))));

  UserList users = testUsersList();
  CHECK(5 == users.size());
  CHECK(users.check("admin", "secret"));
  CHECK(!users.check("admin", "Secret"));
  CHECK(!users.check("nobody", "secret"));

  uint8_t lo[16]    = { 127, 0, 0, 1 };
  uint8_t lo13[16]  = { 127, 0, 0, 13 };
  uint8_t lan[16]   = { 192, 168, 1, 2 };
  uint8_t ip6lo[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
  std::vector<std::string> remotes = users.check("local", "secret")->remotes;
  CHECK(remoteAllowed(remotes, lo, false));
  CHECK(!remoteAllowed(remotes, lo13, false));
  CHECK(!remoteAllowed(remotes, lan, false));
  CHECK(remoteAllowed(remotes, ip6lo, true));
  CHECK(remoteAllowed({}, lan, false));
  CHECK(!remoteAllowed({ "-192.168.0.0/16" }, lan, false));
  CHECK(remoteAllowed({ "-10.0.0.0/8" }, lan, false)); // only denies

  std::string err;
  UserList u2;
  CHECK(!u2.loadJson(json::parse(R"({"users":[{"name":"a"}]})"), err));
  CHECK(!u2.loadJson(json::parse(R"({"users":[{"name":"a","password":"x"},{"name":"a","password":"y"}]})"), err));
  CHECK(!u2.loadJson(json::parse(R"({"people":[]})"), err));
}

///////////////////////////////////////////////////////////////////////////////
//                      Logins and rights (JSON requests)
///////////////////////////////////////////////////////////////////////////////

static json
req(const ApiContext &ctx, ClientSession &session, const std::string &request)
{
  return json::parse(handleRequest(ctx, session, request));
}

static void
testJsonAccess()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));
  UserList users = testUsersList();

  uint8_t lo[16] = { 127, 0, 0, 1 };
  ApiContext ctx;
  ctx.store     = &store;
  ctx.users     = &users;
  ctx.now       = 5000;
  ctx.steadyNow = 100;
  ctx.ip        = lo;

  // Nothing before a login
  ClientSession anon;
  json r = req(ctx, anon, R"({"id":1,"cmd":"get","name":"temp"})");
  CHECK((r["ok"] == false) && (r["id"] == 1));
  CHECK(std::string::npos != r["error"].get<std::string>().find("log in"));

  // Read only user
  ClientSession reader;
  r = req(ctx, reader, R"({"cmd":"login","user":"user","password":"secret"})");
  CHECK((r["ok"] == true) && (r["access"] == "read") && (r["user"] == "user"));
  CHECK(req(ctx, reader, R"({"cmd":"get","name":"temp"})")["ok"] == true);
  CHECK(req(ctx, reader, R"({"cmd":"list"})")["ok"] == true);
  r = req(ctx, reader, R"({"cmd":"set","name":"counter","value":1})");
  CHECK((r["ok"] == false) && (std::string::npos != r["error"].get<std::string>().find("variable-write")));
  r = req(ctx, reader, R"({"cmd":"create","name":"x"})");
  CHECK((r["ok"] == false) && (std::string::npos != r["error"].get<std::string>().find("variable-create")));

  // Writer
  ClientSession writer;
  CHECK(req(ctx, writer, R"({"cmd":"login","user":"writer","password":"secret"})")["access"] == "write");
  r = req(ctx, writer, R"({"cmd":"set","name":"counter","value":5})");
  CHECK((r["ok"] == true) && (r["variable"]["value"] == 5));
  CHECK(r["variable"]["changed"] == 5000);
  CHECK(r["variable"]["change-time"] == isoTime(5000));
  CHECK(req(ctx, writer, R"({"cmd":"create","name":"x"})")["ok"] == false);

  // Creator, only from where the users file allows
  ClientSession creator;
  r = req(ctx, creator, R"({"cmd":"login","user":"local","password":"secret"})");
  CHECK((r["ok"] == true) && (r["access"] == "create"));
  r = req(ctx, creator,
          R"({"cmd":"create","name":"msg","type":"string","size":20,"persistent":true,"value":"hello","unit":"text"})");
  CHECK(r["ok"] == true);
  CHECK((r["variable"]["type"] == "string") && (r["variable"]["size"] == 20) && (r["variable"]["value"] == "hello"));
  CHECK((r["variable"]["created"] == true) && (r["variable"]["persistent"] == true) && (r["variable"]["access"] == "rw"));
  CHECK(req(ctx, creator, R"({"cmd":"create","name":"msg"})")["ok"] == false);
  CHECK(req(ctx, creator, R"({"cmd":"create","name":"y","type":"color"})")["ok"] == false);
  CHECK(req(ctx, creator, R"({"cmd":"create","name":"y","type":"date","value":"2026-12-29"})")["variable"]["value"] ==
        "2026-12-29");
  r = req(ctx, creator, R"({"cmd":"delete","name":"temp"})");
  CHECK((r["ok"] == false) && (std::string::npos != r["error"].get<std::string>().find("configuration")));
  CHECK(req(ctx, creator, R"({"cmd":"delete","name":"y"})")["ok"] == true);
  CHECK(!store.get("y"));

  uint8_t lo13[16] = { 127, 0, 0, 13 };
  ApiContext from13 = ctx;
  from13.ip         = lo13;
  ClientSession refused;
  CHECK(req(from13, refused, R"({"cmd":"login","user":"local","password":"secret"})")["ok"] == false);

  // A user without variable rights
  ClientSession ev;
  r = req(ctx, ev, R"({"cmd":"login","user":"events","password":"secret"})");
  CHECK((r["ok"] == false) && (std::string::npos != r["error"].get<std::string>().find("no variable rights")));

  // Three wrong passwords close the connection
  ClientSession guesser;
  for (int i = 0; i < 3; i++) {
    CHECK(req(ctx, guesser, R"({"cmd":"login","user":"admin","password":"guess"})")["ok"] == false);
  }
  CHECK(guesser.closeRequested);

  // Without users everyone reads and writes, but does not create
  ApiContext open = ctx;
  open.users      = nullptr;
  ClientSession any;
  CHECK(req(open, any, R"({"cmd":"set","name":"counter","value":6})")["ok"] == true);
  CHECK(req(open, any, R"({"cmd":"create","name":"z"})")["ok"] == false);

  // Timer reports
  ClientSession t;
  CHECK(req(ctx, t, R"({"cmd":"login","user":"user","password":"secret"})")["ok"] == true);
  r = req(ctx, t, R"({"cmd":"timer","names":["temp","counter"],"interval":10})");
  CHECK((r["ok"] == true) && (r["timers"]["temp"] == 10) && (r["timers"]["counter"] == 10));
  CHECK(110.0 == t.timers["temp"].next);
  CHECK(req(ctx, t, R"({"cmd":"timer","name":"nope","interval":10})")["ok"] == false);
  CHECK(req(ctx, t, R"({"cmd":"timer","interval":99999999})")["ok"] == false);
  r = req(ctx, t, R"({"cmd":"timer","name":"temp","interval":0})");
  CHECK((r["ok"] == true) && !r["timers"].contains("temp"));
  CHECK(req(ctx, t, R"({"cmd":"timer","interval":5})")["timers"]["*"] == 5);
  CHECK(!t.textPush);

  // Push messages
  Variable var = *store.get("msg");
  json p      = json::parse(pushMessage("timer", var, false, false));
  CHECK((p["event"] == "timer") && (p["variable"]["value"] == "hello"));
  CHECK(json::parse(pushMessage("deleted", var, false, false))["name"] == "msg");
  CHECK(json::parse(pushMessage("created", var, false, false))["variable"]["name"] == "msg");
  CHECK("AUTO msg,TIMER,\"hello\"," + isoTime(5000) + "\r\n" == pushMessage("timer", var, false, true));
  CHECK("DELETED msg\r\n" == pushMessage("deleted", var, false, true));
}

///////////////////////////////////////////////////////////////////////////////
//                              Text commands
///////////////////////////////////////////////////////////////////////////////

static void
testTextCommands()
{
  VariableStore store;
  std::string err;
  CHECK(store.configure(baseConfig(), err));
  UserList users = testUsersList();

  uint8_t lo[16] = { 127, 0, 0, 1 };
  ApiContext ctx;
  ctx.store     = &store;
  ctx.users     = &users;
  ctx.now       = 7000;
  ctx.steadyNow = 50;
  ctx.ip        = lo;

  ClientSession s;
  CHECK(0 == handleRequest(ctx, s, "READ temp").rfind("-OK - log in", 0));
  CHECK("+OK - Password please.\r\n" == handleRequest(ctx, s, "user local"));
  CHECK("-OK - wrong user or password\r\n" == handleRequest(ctx, s, "PASS nope"));
  CHECK(0 == handleRequest(ctx, s, "PASS secret").rfind("-OK - USER first", 0));
  CHECK("+OK - Password please.\r\n" == handleRequest(ctx, s, "USER local"));
  CHECK("+OK - Logged in (create).\r\n" == handleRequest(ctx, s, "PASS secret"));

  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "WRITE counter,12"));
  CHECK("12\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "READ counter"));
  CHECK(isoTime(7000) + "\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "change counter"));
  CHECK("never\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "CHANGE big"));
  CHECK(0 == handleRequest(ctx, s, "WRITE temp,3").rfind("-OK - variable 'temp' is read only", 0));
  CHECK(0 == handleRequest(ctx, s, "WRITE counter,abc").rfind("-OK - the value is not valid", 0));
  CHECK(0 == handleRequest(ctx, s, "READ nope").rfind("-OK - no variable", 0));
  CHECK(0 == handleRequest(ctx, s, "FROB").rfind("-OK - unknown command", 0));

  // Create a string: commas and quotes in values
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "CREATE greeting,no,string,32"));
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "WRITE greeting,\"Hi, \\\"you\\\"\""));
  CHECK("\"Hi, \\\"you\\\"\"\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "READ greeting"));
  CHECK("Hi, \"you\"" == store.get("greeting")->value.toString());
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "WRITE greeting,plain, with comma"));
  CHECK("plain, with comma" == store.get("greeting")->value.toString());
  CHECK(0 == handleRequest(ctx, s, "WRITE greeting,\"open").rfind("-OK - the value has", 0));

  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "CREATE level,yes"));
  CHECK(VarType::Double == store.get("level")->value.type());
  CHECK(store.get("level")->persistent);
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "CREATE when,no,date"));
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "WRITE when,2026-12-29"));
  CHECK("2026-12-29\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "READ when"));
  CHECK(0 == handleRequest(ctx, s, "CREATE level,yes").rfind("-OK - there is already", 0));
  CHECK(0 == handleRequest(ctx, s, "CREATE x,maybe").rfind("-OK - persistent must be", 0));
  CHECK(0 == handleRequest(ctx, s, "CREATE x,no,blob").rfind("-OK - unknown type", 0));
  CHECK(0 == handleRequest(ctx, s, "CREATE x").rfind("-OK - CREATE name", 0));

  std::string list = handleRequest(ctx, s, "LIST");
  CHECK(std::string::npos != list.find("temp,float,r,yes\r\n"));
  CHECK(std::string::npos != list.find("greeting,string,rw,no\r\n"));

  // AUTO
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "AUTO counter,CHANGE,ON"));
  CHECK(s.textPush && s.names.count("counter"));
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "AUTO temp,TIMER,30"));
  CHECK((30 == s.timers["temp"].interval) && (80.0 == s.timers["temp"].next));
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "AUTO temp,TIMER,0"));
  CHECK(!s.timers.count("temp"));
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "auto counter,change,off"));
  CHECK(!s.subscribed());
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "AUTO *,CHANGE,ON"));
  CHECK(s.all);
  CHECK(0 == handleRequest(ctx, s, "AUTO counter,CHANGE,OFF").rfind("-OK - subscribed to all", 0));
  CHECK(0 == handleRequest(ctx, s, "AUTO nope,CHANGE,ON").rfind("-OK - no variable", 0));
  CHECK(0 == handleRequest(ctx, s, "AUTO counter,SOMETIMES,1").rfind("-OK - AUTO", 0));
  CHECK(0 == handleRequest(ctx, s, "AUTO counter,TIMER,soon").rfind("-OK - AUTO", 0));

  Variable c = *store.get("counter");
  CHECK("AUTO counter,CHANGE,12," + isoTime(7000) + "\r\n" == pushMessage("update", c, true, true));

  // DELETE forgets the subscriptions of the variable
  handleRequest(ctx, s, "AUTO greeting,TIMER,5");
  CHECK("+OK - Success.\r\n" == handleRequest(ctx, s, "DELETE greeting"));
  CHECK(!s.timers.count("greeting") && !store.get("greeting"));
  CHECK(0 == handleRequest(ctx, s, "DELETE temp").rfind("-OK - variable 'temp' is in the configuration", 0));

  // Several lines in one message; MDF; HELP; QUIT
  CHECK("+OK - Success.\r\n+OK - Success.\r\n" == handleRequest(ctx, s, "NOOP\r\nNOOP\r\n"));
  std::string mdf = handleRequest(ctx, s, "MDF");
  CHECK((0 == mdf.rfind("<?xml", 0)) && (std::string::npos != mdf.find("</vscp>\r\n+OK - Success.\r\n")));
  CHECK(std::string::npos != handleRequest(ctx, s, "HELP").find("AUTO name,TIMER,secs"));
  CHECK(0 == handleRequest(ctx, s, "QUIT").rfind("+OK", 0));
  CHECK(s.closeRequested);

  // A read only user
  ClientSession r;
  handleRequest(ctx, r, "USER user");
  CHECK("+OK - Logged in (read).\r\n" == handleRequest(ctx, r, "PASS secret"));
  CHECK(0 == handleRequest(ctx, r, "WRITE counter,1").rfind("-OK - permission denied: needs the variable-write", 0));
  CHECK(0 == handleRequest(ctx, r, "CREATE q,no").rfind("-OK - permission denied: needs the variable-create", 0));
  CHECK(0 == handleRequest(ctx, r, "READ counter").rfind("12\r\n", 0));
}

int
main()
{
  testTypes();
  testLayout();
  testEvents();
  testGuidFilter();
  testRegisters();
  testAggregation();
  testPersistence();
  testMdf();
  testWsApi();
  testSubscribe();
  testTextTypes();
  testCreateDelete();
  testUsers();
  testJsonAccess();
  testTextCommands();

  printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
