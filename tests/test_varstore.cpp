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
  CHECK(!parseVarType("string", t));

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

  printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
