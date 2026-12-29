// test-variable.cpp
//
// Tests of vscpl2drv-variable: the report encoding, then the driver through
// the Level II driver API, as a node: variables from events, registers, the
// protocol events, reports, persistence and the websocket.
//
// Usage: test-variable <path to the driver library>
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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define getpid _getpid
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <canal.h>
#include <mongoose.h>
#include <fstream>
#include "users.h"
#include <nlohmann/json.hpp>
#include <vscp-class.h>
#include <vscp-type.h>
#include <vscp.h>

#include "measurement.h"
#include "report.h"

using json = nlohmann::json;

typedef long (*fnOpen)(const char *, const char *);
typedef int (*fnClose)(long);
typedef int (*fnWrite)(long, const vscpEvent *, unsigned long);
typedef int (*fnRead)(long, vscpEvent *, unsigned long);

static fnOpen pOpen;
static fnClose pClose;
static fnWrite pWrite;
static fnRead pRead;

static int g_passed = 0;
static int g_failed = 0;

static const uint8_t g_guid[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
                                    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x00, 0x02 };
static const uint8_t g_node[16] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                    0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10 };

static void
check(bool ok, const std::string &what)
{
  printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
  ok ? g_passed++ : g_failed++;
}

static bool
closeTo(double a, double b, double tol = 1e-6)
{
  return std::fabs(a - b) <= tol;
}

static void
sleepMs(int ms)
{
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

static void
putFloat(std::vector<uint8_t> &d, float f)
{
  uint32_t u;
  memcpy(&u, &f, 4);
  for (int i = 3; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(u >> (8 * i)));
  }
}

// A CLASS1.MEASUREMENT value, float coding
static std::vector<uint8_t>
measData(float value, int sensor = 0, int unit = 1)
{
  std::vector<uint8_t> d = { static_cast<uint8_t>(0xA0 | (unit << 3) | sensor) };
  putFloat(d, value);
  return d;
}

static void
sendTo(long h, uint16_t vscpClass, uint16_t vscpType, std::vector<uint8_t> data)
{
  vscpEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.vscp_class = vscpClass;
  ev.vscp_type  = vscpType;
  memcpy(ev.GUID, g_node, 16);
  ev.sizeData = static_cast<uint16_t>(data.size());
  ev.pdata    = data.empty() ? nullptr : data.data();
  pWrite(h, &ev, 0);
}

struct rxEvent {
  uint16_t vscpClass;
  uint16_t vscpType;
  uint8_t guid[16];
  uint16_t head;
  std::vector<uint8_t> data;
  double when; // ms since the collection started
};

// Events from the driver for a while (or until done says stop)
static std::vector<rxEvent>
collect(long h, int ms, const std::function<bool(const std::vector<rxEvent> &)> &done = nullptr)
{
  std::vector<rxEvent> out;
  auto t0  = std::chrono::steady_clock::now();
  auto end = t0 + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    vscpEvent ev;
    memset(&ev, 0, sizeof(ev));
    if (CANAL_ERROR_SUCCESS != pRead(h, &ev, 20)) {
      continue;
    }
    rxEvent r;
    r.vscpClass = ev.vscp_class;
    r.vscpType  = ev.vscp_type;
    r.head      = ev.head;
    memcpy(r.guid, ev.GUID, 16);
    if (ev.pdata) {
      r.data.assign(ev.pdata, ev.pdata + ev.sizeData);
    }
    delete[] ev.pdata;
    r.when = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    out.push_back(r);
    if (done && done(out)) {
      break;
    }
  }
  return out;
}

static std::vector<rxEvent>
only(const std::vector<rxEvent> &all, uint16_t vscpClass, uint16_t vscpType)
{
  std::vector<rxEvent> out;
  for (const rxEvent &e : all) {
    if ((e.vscpClass == vscpClass) && (e.vscpType == vscpType)) {
      out.push_back(e);
    }
  }
  return out;
}

static double
valueOf(const rxEvent &e)
{
  measurement m;
  return decodeMeasurement(e.vscpClass, e.vscpType, e.data.data(), e.data.size(), m) ? m.value : NAN;
}

// Read registers over CLASS2.PROTOCOL; the bytes, or empty
static std::vector<uint8_t>
readRegs(long h, uint32_t reg, uint16_t count)
{
  std::vector<uint8_t> d(g_guid, g_guid + 16);
  for (int i = 3; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(reg >> (8 * i)));
  }
  d.push_back(static_cast<uint8_t>(count >> 8));
  d.push_back(static_cast<uint8_t>(count & 0xFF));
  sendTo(h, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_READ_REGISTER, d);
  auto ev = collect(h, 2000, [](const std::vector<rxEvent> &v) {
    return !only(v, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE).empty();
  });
  auto resp = only(ev, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE);
  if (resp.empty() || (resp[0].data.size() < 4)) {
    return {};
  }
  return std::vector<uint8_t>(resp[0].data.begin() + 4, resp[0].data.end());
}

static float
beFloat(const std::vector<uint8_t> &d, size_t pos)
{
  uint32_t u = 0;
  for (size_t i = 0; i < 4; i++) {
    u = (u << 8) | d[pos + i];
  }
  float f;
  memcpy(&f, &u, 4);
  return f;
}

// ---------------------------------------------------------------------------
// A small websocket client
// ---------------------------------------------------------------------------

struct wsClient {
  bool bOpen   = false;
  bool bClosed = false;
  int status   = 0;
  std::vector<std::string> messages;
};

static void
wsHandler(struct mg_connection *c, int ev, void *ev_data)
{
  wsClient *w = static_cast<wsClient *>(c->fn_data);
  if (MG_EV_WS_OPEN == ev) {
    w->bOpen = true;
  }
  else if (MG_EV_WS_MSG == ev) {
    struct mg_ws_message *wm = static_cast<struct mg_ws_message *>(ev_data);
    w->messages.push_back(std::string(wm->data.buf, wm->data.len));
  }
  else if (MG_EV_ERROR == ev) {
    if ((c->recv.len >= 12) && (0 == memcmp(c->recv.buf, "HTTP/1.", 7))) {
      w->status = atoi(reinterpret_cast<const char *>(c->recv.buf) + 9);
    }
    w->bClosed = true;
  }
  else if (MG_EV_CLOSE == ev) {
    w->bClosed = true;
  }
}

static void
pollUntil(struct mg_mgr *mgr, int ms, const std::function<bool()> &done)
{
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while ((std::chrono::steady_clock::now() < end) && !done()) {
    mg_mgr_poll(mgr, 20);
  }
}


// ---------------------------------------------------------------------------
// A small text (tcp) client
// ---------------------------------------------------------------------------

struct tcpClient {
  bool bOpen   = false;
  bool bClosed = false;
  std::string data;
};

static void
tcpHandler(struct mg_connection *c, int ev, void *ev_data)
{
  (void) ev_data;
  tcpClient *t = static_cast<tcpClient *>(c->fn_data);
  if (MG_EV_CONNECT == ev) {
    t->bOpen = true;
  }
  else if (MG_EV_READ == ev) {
    t->data.append(reinterpret_cast<const char *>(c->recv.buf), c->recv.len);
    mg_iobuf_del(&c->recv, 0, c->recv.len);
  }
  else if ((MG_EV_CLOSE == ev) || (MG_EV_ERROR == ev)) {
    t->bClosed = true;
  }
}

// ---------------------------------------------------------------------------

int
main(int argc, char *argv[])
{
  if (argc < 2) {
    printf("Usage: test-variable <driver library>\n");
    return 1;
  }

  // ---- The report encoding: each one decoded again ----
  {
    struct encCase {
      const char *what;
      json cfg;
      double value;
      double expect;
    };
    std::vector<encCase> cases = {
      { "class 10 float", { { "class", 10 }, { "type", 6 }, { "sensor-index", 2 }, { "unit", 1 }, { "interval", 1 } }, 21.5, 21.5 },
      { "class 10 normalized, 2 decimals", { { "class", 10 }, { "type", 6 }, { "coding", "normalized" }, { "interval", 1 } }, -3.14159, -3.14 },
      { "class 10 normalized, 0 decimals", { { "class", 10 }, { "type", 6 }, { "coding", "normalized" }, { "decimals", 0 }, { "interval", 1 } }, 1234.6, 1235 },
      { "class 10 integer", { { "class", 10 }, { "type", 1 }, { "coding", "integer" }, { "interval", 1 } }, 70000, 70000 },
      { "class 10 string", { { "class", 10 }, { "type", 6 }, { "coding", "string" }, { "decimals", 1 }, { "interval", 1 } }, -12.34, -12.3 },
      { "class 11 (X1) float", { { "class", 11 }, { "type", 6 }, { "interval", 1 } }, 5.25, 5.25 },
      { "class 60 double", { { "class", 60 }, { "type", 6 }, { "interval", 1 } }, 1.0 / 3.0, 1.0 / 3.0 },
      { "class 70 float", { { "class", 70 }, { "type", 6 }, { "interval", 1 } }, 7.5, 7.5 },
      { "class 65 zone, normalized", { { "class", 65 }, { "type", 6 }, { "coding", "normalized" }, { "index", 3 }, { "zone", 4 }, { "subzone", 5 }, { "interval", 1 } }, 19.87, 19.87 },
      { "class 85 set value zone, float", { { "class", 85 }, { "type", 6 }, { "zone", 1 }, { "interval", 1 } }, 22.0, 22.0 },
      { "class 1040 string", { { "class", 1040 }, { "type", 6 }, { "sensor-index", 9 }, { "unit", 1 }, { "decimals", 3 }, { "interval", 1 } }, 2.71828, 2.718 },
      { "class 1060 double", { { "class", 1060 }, { "type", 6 }, { "sensor-index", 200 }, { "zone", 7 }, { "unit", 1 }, { "interval", 1 } }, -40.125, -40.125 },
    };
    for (const encCase &c : cases) {
      reportCfg rc;
      std::string err;
      std::vector<uint8_t> data;
      measurement m;
      bool ok = parseReport(c.cfg, rc, err) && encodeReport(rc, c.value, data, err) &&
                decodeMeasurement(rc.vscpClass, rc.vscpType, data.data(), data.size(), m) &&
                closeTo(m.value, c.expect, 1e-5) &&
                ((60 == rc.vscpClass) || (70 == rc.vscpClass) || ((m.sensorIndex == rc.sensorIndex) && (m.unit == rc.unit))) &&
                (!m.bZone || (1040 == rc.vscpClass) || (1060 == rc.vscpClass) || ((m.zone == rc.zone) && (m.subzone == rc.subzone)));
      check(ok, std::string("Report ") + c.what + " decodes to " + std::to_string(c.expect) + (err.empty() ? "" : " (" + err + ")"));
    }
    reportCfg rc;
    std::string err;
    std::vector<uint8_t> data;
    check(parseReport({ { "class", 65 }, { "type", 6 }, { "coding", "string" }, { "interval", 1 } }, rc, err) &&
            !encodeReport(rc, -123.45, data, err),
          "A string too long for a zone event is refused: " + err);
    check(parseReport({ { "class", 10 }, { "type", 1 }, { "coding", "integer" }, { "interval", 1 } }, rc, err) &&
            encodeReport(rc, -1, data, err) && (2 == data.size()) && (0xFF == data[1]),
          "Integer -1 in one byte");
    for (const json &bad : { json({ { "type", 6 } }),
                             json({ { "class", 20 }, { "type", 6 }, { "interval", 1 } }),
                             json({ { "class", 10 }, { "type", 6 }, { "sensor-index", 8 }, { "interval", 1 } }),
                             json({ { "class", 10 }, { "type", 300 }, { "interval", 1 } }),
                             json({ { "class", 10 }, { "type", 6 }, { "coding", "bcd" }, { "interval", 1 } }),
                             json({ { "class", 10 }, { "interval", "5m" } }) }) {
      check(!parseReport(bad, rc, err), "Refused report " + bad.dump() + ": " + err);
    }
    double s;
    check(parseSeconds(json("1h30m"), s) && closeTo(s, 5400) && parseSeconds(json(2.5), s) && closeTo(s, 2.5) &&
            !parseSeconds(json("5x"), s) && !parseSeconds(json("1h30"), s),
          "Times: 1h30m, 2.5; 5x and 1h30 refused");
  }

  // ---- Load the driver ----
#ifdef _WIN32
  HMODULE lib = LoadLibraryA(argv[1]);
  if (nullptr == lib) {
    printf("Can not load %s (error %lu)\n", argv[1], GetLastError());
    return 1;
  }
#define SYM(name) GetProcAddress(lib, name)
#else
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (nullptr == lib) {
    printf("Can not load %s: %s\n", argv[1], dlerror());
    return 1;
  }
#define SYM(name) dlsym(lib, name)
#endif
  pOpen  = (fnOpen) SYM("VSCPOpen");
  pClose = (fnClose) SYM("VSCPClose");
  pWrite = (fnWrite) SYM("VSCPWrite");
  pRead  = (fnRead) SYM("VSCPRead");
  check(pOpen && pClose && pWrite && pRead, "The driver API is exported");
  if (!(pOpen && pClose && pWrite && pRead)) {
    return 1;
  }

  std::filesystem::path dir =
    std::filesystem::temp_directory_path() / ("vscpl2drv-variable-test-" + std::to_string(getpid()));
  std::filesystem::remove_all(dir);
  std::string persist = (dir / "sub" / "variables.json").generic_string();
  int port            = 20000 + (getpid() % 20000);
  std::string wsUrl   = "ws://127.0.0.1:" + std::to_string(port);

  json cfg = {
    { "persistence-path", persist },
    { "save-interval", 0 },
    { "heartbeat-interval", 0 },
    { "name", "test variables" },
    { "logging", { { "console-enable-log", false } } },
    { "websocket", { { "enable", true }, { "url", wsUrl }, { "path", "/variables" }, { "token", "secret" } } },
    { "variables",
      json::array({
        { { "name", "outdoor" }, { "type", "float" }, { "persistent", true },
          { "source", { { "class", 10 }, { "type", 6 }, { "sensor-index", 0 } } },
          { "report", { { "class", 10 }, { "type", 6 }, { "sensor-index", 2 }, { "unit", 1 }, { "interval", 0.5 } } } },
        { { "name", "setpoint" }, { "type", "int16_t" }, { "access", "rw" }, { "persistent", true }, { "default", 21 },
          { "report", { { "class", 1060 }, { "type", 6 }, { "sensor-index", 5 }, { "zone", 1 }, { "unit", 1 }, { "on-change", true }, { "priority", 1 } } } },
        { { "name", "level" }, { "type", "double" },
          { "source", { { "class", 10 }, { "type", 2 }, { "sensor-index", 1 } } },
          { "report", { { "class", 65 }, { "type", 2 }, { "coding", "normalized" }, { "decimals", 2 }, { "index", 3 }, { "zone", 4 }, { "subzone", 5 }, { "interval", 0.5 }, { "max-age", 1 } } } },
        { { "name", "counter" }, { "type", "uint32_t" },
          { "source", { { "class", 10 }, { "type", 1 } } },
          { "report", { { "class", 10 }, { "type", 1 }, { "coding", "integer" }, { "on-change", true }, { "min-interval", 0.5 } } } },
      }) },
  };

  long h = pOpen(cfg.dump().c_str(), (const char *) g_guid);
  check(0 != h, "VSCPOpen");
  if (h) {
    // Timed reports: outdoor each 0.5 s (its default 0), level not yet (max-age, never set)
    auto ev     = collect(h, 1300);
    auto out    = only(ev, 10, 6);
    auto lvl    = only(ev, 65, 2);
    bool guidOk = !out.empty() && (0 == memcmp(out[0].guid, g_guid, 16));
    bool beatOk = (out.size() >= 2) && (out.size() <= 3) && (out[1].when - out[0].when > 350) && (out[1].when - out[0].when < 700);
    check(beatOk && guidOk && closeTo(valueOf(out[0]), 0),
          "outdoor is reported each 0.5 s, from the driver's GUID (" + std::to_string(out.size()) + " in 1.3 s)");
    check(lvl.empty(), "level (max-age 1 s) is not reported before it has a value");

    sendTo(h, 10, 6, measData(18.25f, 0));
    sendTo(h, 10, 6, measData(99.0f, 1)); // Sensor 1: not outdoor
    sendTo(h, 10, 2, measData(1.236f, 1, 0));
    ev  = collect(h, 1100);
    out = only(ev, 10, 6);
    lvl = only(ev, 65, 2);
    check(!out.empty() && closeTo(valueOf(out.back()), 18.25), "outdoor is 18.25 from the event of sensor 0");
    measurement m;
    bool zoneOk = !lvl.empty() && decodeMeasurement(65, 2, lvl[0].data.data(), lvl[0].data.size(), m) &&
                  (3 == m.index) && (4 == m.zone) && (5 == m.subzone) && closeTo(m.value, 1.24, 1e-9);
    check(zoneOk, "level is reported as CLASS1.MEASUREZONE, normalized, 2 decimals: 1.24, index 3, zone 4, subzone 5");

    // Registers
    std::vector<uint8_t> regs = readRegs(h, 0, 18);
    check((18 == regs.size()) && closeTo(beFloat(regs, 0), 18.25) && (0 == regs[4]) && (21 == regs[5]),
          "Registers: outdoor at 0-3 (18.25), setpoint at 4-5 (21)");

    // Write the set point: an on-change report as CLASS2.MEASUREMENT_FLOAT
    std::vector<uint8_t> w(g_guid, g_guid + 16);
    w.insert(w.end(), { 0, 0, 0, 4, 0, 25 });
    sendTo(h, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_WRITE_REGISTER, w);
    ev       = collect(h, 1000, [](const std::vector<rxEvent> &v) {
      return !only(v, 1060, 6).empty() && !only(v, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE).empty();
    });
    auto set = only(ev, 1060, 6);
    bool setOk = !set.empty() && decodeMeasurement(1060, 6, set[0].data.data(), set[0].data.size(), m) &&
                 closeTo(m.value, 25) && (5 == m.sensorIndex) && (1 == m.zone) && (1 == m.unit) &&
                 (1 == ((set[0].head >> 5) & 7));
    check(setOk, "Writing setpoint 25 sends it at once as CLASS2.MEASUREMENT_FLOAT, sensor 5, zone 1, priority 1");
    auto wr = only(ev, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE);
    check(!wr.empty() && (6 == wr[0].data.size()) && (25 == wr[0].data[5]), "The write is answered with the new value");

    // On change with min-interval: the first at once, the last of a burst 0.5 s later
    sendTo(h, 10, 1, { 0x60, 0x05 });
    sendTo(h, 10, 1, { 0x60, 0x06 });
    sendTo(h, 10, 1, { 0x60, 0x07 });
    ev       = collect(h, 1200);
    auto cnt = only(ev, 10, 1);
    check((cnt.size() >= 2) && closeTo(valueOf(cnt[0]), 5) && closeTo(valueOf(cnt.back()), 7) && (cnt[1].when - cnt[0].when > 400),
          "counter (on change, min-interval 0.5 s): 5 at once, then 7 after 0.5 s (" + std::to_string(cnt.size()) + " reports)");

    // level stops when it is older than max-age (1 s)
    ev = collect(h, 1500);
    check(only(ev, 65, 2).empty() || (only(ev, 65, 2).back().when < 700),
          "level is no longer reported when it is more than 1 s old");

    // Who is there
    sendTo(h, VSCP_CLASS1_PROTOCOL, VSCP_TYPE_PROTOCOL_WHO_IS_THERE, { 0xFF });
    ev       = collect(h, 1000, [](const std::vector<rxEvent> &v) {
      return !only(v, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE).empty();
    });
    auto who = only(ev, VSCP_CLASS2_PROTOCOL, VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE);
    check(!who.empty() && (who[0].data.size() >= 16) && (0 == memcmp(who[0].data.data(), g_guid, 16)), "Who is there is answered");

    // The websocket
    struct mg_mgr mgr;
    mg_log_set(MG_LL_NONE);
    mg_mgr_init(&mgr);
    wsClient bad;
    mg_ws_connect(&mgr, (wsUrl + "/variables").c_str(), wsHandler, &bad, nullptr);
    pollUntil(&mgr, 2000, [&] { return bad.bClosed || bad.bOpen; });
    check(!bad.bOpen && (401 == bad.status), "Websocket without the token: 401");

    wsClient wc;
    mg_connection *c = mg_ws_connect(&mgr, (wsUrl + "/variables?token=secret").c_str(), wsHandler, &wc, nullptr);
    pollUntil(&mgr, 2000, [&] { return wc.bOpen || wc.bClosed; });
    check(wc.bOpen, "Websocket with the token: open");
    if (wc.bOpen) {
      auto ask = [&](const json &q) {
        wc.messages.clear();
        std::string s = q.dump();
        mg_ws_send(c, s.data(), s.size(), WEBSOCKET_OP_TEXT);
        pollUntil(&mgr, 2000, [&] { return !wc.messages.empty(); });
        return wc.messages.empty() ? json() : json::parse(wc.messages[0]);
      };
      json a = ask({ { "cmd", "get" }, { "name", "outdoor" } });
      check((a["ok"] == true) && closeTo(a["variable"]["value"].get<double>(), 18.25), "Websocket get outdoor: " + a.dump().substr(0, 80));
      a = ask({ { "cmd", "set" }, { "name", "setpoint" }, { "value", 23 } });
      ev = collect(h, 1000, [](const std::vector<rxEvent> &v) { return !only(v, 1060, 6).empty(); });
      set = only(ev, 1060, 6);
      check((a["ok"] == true) && !set.empty() && closeTo(valueOf(set[0]), 23), "Websocket set setpoint 23: reported at once");
      a = ask({ { "cmd", "set" }, { "name", "outdoor" }, { "value", 1 } });
      check(a["ok"] == false, "Websocket set of a read-only variable is refused");
      a = ask({ { "cmd", "subscribe" }, { "names", { "outdoor" } } });
      wc.messages.clear();
      sendTo(h, 10, 6, measData(-4.5f, 0));
      pollUntil(&mgr, 2000, [&] { return !wc.messages.empty(); });
      json u = wc.messages.empty() ? json() : json::parse(wc.messages[0]);
      check(("update" == u["event"]) && closeTo(u["variable"]["value"].get<double>(), -4.5), "Websocket update pushed for a subscribed variable");
    }
    mg_mgr_free(&mgr);

    // Speed: events in until the register has the last value
    const int N = 100000;
    auto t0     = std::chrono::steady_clock::now();
    for (int i = 0; i < N; i++) {
      sendTo(h, 10, 6, measData(static_cast<float>(i % 1000) + ((N - 1 == i) ? 0.5f : 0.0f), 0));
    }
    double writeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    bool bLast     = false;
    int resent     = 0;
    auto deadline  = std::chrono::steady_clock::now() + std::chrono::seconds(120); // QEMU is slow
    auto resendAt  = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!bLast && (std::chrono::steady_clock::now() < deadline)) {
      collect(h, 50); // Reports and updates are not looked at here
      std::vector<uint8_t> r = readRegs(h, 0, 4);
      bLast                  = (4 == r.size()) && closeTo(beFloat(r, 0), (N - 1) % 1000 + 0.5);
      // A full queue (max-queue-size) drops events, maybe the last one on a busy computer:
      // send it again when the driver has had time to empty its queue
      if (!bLast && (std::chrono::steady_clock::now() > resendAt)) {
        sendTo(h, 10, 6, measData(static_cast<float>((N - 1) % 1000) + 0.5f, 0));
        resent++;
        resendAt = std::chrono::steady_clock::now() + std::chrono::seconds(1);
      }
    }
    double allMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(bLast, "100000 events: the last value is in the register");
    if (resent) {
      printf("     The last event was dropped (queue full) and sent again %d time(s): no speed measured.\n", resent);
    }
    else {
      printf("     VSCPWrite: %.2f us per event. Handled: %.0f events/s (%.0f ms for 100000).\n",
             writeMs * 1000.0 / N,
             N / (allMs / 1000.0),
             allMs);
    }
    sendTo(h, 10, 6, measData(-4.5f, 0)); // The value the restart test expects
    sleepMs(200);

    pClose(h);
    check(std::filesystem::exists(persist), "The persistent variables are saved at close, the folder made");

    // After a restart
    h = pOpen(cfg.dump().c_str(), (const char *) g_guid);
    regs = (0 != h) ? readRegs(h, 0, 6) : std::vector<uint8_t>();
    check((6 == regs.size()) && closeTo(beFloat(regs, 0), -4.5) && (23 == regs[5]),
          "After a restart outdoor is -4.5 and setpoint 23 (persistent)");
    if (h) {
      pClose(h);
    }
  }


  // ---- Users, the text interface, created variables, timer reports ----
  {
    std::filesystem::path udir =
      std::filesystem::temp_directory_path() / ("vscpl2drv-variable-users-" + std::to_string(getpid()));
    std::filesystem::remove_all(udir);
    std::filesystem::create_directories(udir);
    std::string usersPath   = (udir / "users.json").generic_string();
    std::string persistPath = (udir / "variables.json").generic_string();
    {
      json users = { { "users",
                       json::array({ { { "name", "admin" },
                                       { "password", vscpvar::passwordHash("admin", "secret") },
                                       { "rights", "admin" },
                                       { "remotes", json::array({ "+127.0.0.0/8" }) } },
                                     { { "name", "reader" },
                                       { "password", vscpvar::passwordHash("reader", "pw") },
                                       { "rights", "user" } } }) } };
      std::ofstream out(usersPath);
      out << users.dump(2);
    }
    int uport          = 20000 + ((getpid() + 7) % 20000);
    std::string uwsUrl = "ws://127.0.0.1:" + std::to_string(uport);
    std::string tcpUrl = "tcp://127.0.0.1:" + std::to_string(uport + 1);
    json ucfg          = {
      { "persistence-path", persistPath },
      { "save-interval", 0 },
      { "heartbeat-interval", 0 },
      { "path-users", usersPath },
      { "logging", { { "console-enable-log", false } } },
      { "websocket", { { "enable", true }, { "url", uwsUrl }, { "path", "/variables" } } },
      { "tcp", { { "enable", true }, { "url", tcpUrl } } },
      { "variables",
        json::array({ { { "name", "setpoint" }, { "type", "int16_t" }, { "access", "rw" }, { "default", 21 } },
                      { { "name", "label" }, { "type", "string" }, { "size", 12 }, { "access", "rw" },
                        { "default", "start" } } }) },
    };

    long uh = pOpen(ucfg.dump().c_str(), (const char *) g_guid);
    check(0 != uh, "VSCPOpen with users, websocket and tcp");
    if (uh) {
      struct mg_mgr mgr;
      mg_log_set(MG_LL_NONE);
      mg_mgr_init(&mgr);

      tcpClient tc;
      mg_connection *tcon = mg_connect(&mgr, tcpUrl.c_str(), tcpHandler, &tc);
      pollUntil(&mgr, 2000, [&] { return std::string::npos != tc.data.find("\r\n"); });
      check(0 == tc.data.rfind("+OK - VSCP variable driver text interface", 0), "Text interface: welcome line");

      // Send a command and wait for the line that ends its response
      auto cmd = [&](const std::string &line) {
        tc.data.clear();
        std::string s = line + "\r\n";
        mg_send(tcon, s.data(), s.size());
        pollUntil(&mgr, 2000, [&] {
          return (std::string::npos != tc.data.find("+OK")) || (std::string::npos != tc.data.find("-OK"));
        });
        pollUntil(&mgr, 50, [] { return false; }); // The rest of the response
        return tc.data;
      };

      check(0 == cmd("READ setpoint").rfind("-OK - log in", 0), "Text: READ before login is refused");
      cmd("USER admin");
      check(0 == cmd("PASS secret").rfind("+OK - Logged in (create)", 0), "Text: admin logs in");
      check("21\r\n+OK - Success.\r\n" == cmd("READ setpoint"), "Text: READ setpoint");
      check("\"start\"\r\n+OK - Success.\r\n" == cmd("READ label"), "Text: READ a string (quoted)");
      check("+OK - Success.\r\n" == cmd("CREATE note,yes,string,16"), "Text: CREATE a persistent string");
      check("+OK - Success.\r\n" == cmd("WRITE note,\"hello, world\""), "Text: WRITE it");
      check("+OK - Success.\r\n" == cmd("AUTO note,CHANGE,ON"), "Text: AUTO note,CHANGE,ON");

      // A websocket client logs in with HTTP basic auth and changes note
      wsClient refused;
      mg_ws_connect(&mgr, (uwsUrl + "/variables").c_str(), wsHandler, &refused,
                    "Authorization: Basic %s\r\n", "YWRtaW46d3Jvbmc="); // admin:wrong
      pollUntil(&mgr, 2000, [&] { return refused.bClosed || refused.bOpen; });
      check(!refused.bOpen && (401 == refused.status), "Websocket with a wrong password: 401");

      wsClient wc;
      mg_connection *wcon = mg_ws_connect(&mgr, (uwsUrl + "/variables").c_str(), wsHandler, &wc,
                                          "Authorization: Basic %s\r\n", "YWRtaW46c2VjcmV0"); // admin:secret
      pollUntil(&mgr, 2000, [&] { return wc.bOpen || wc.bClosed; });
      check(wc.bOpen, "Websocket with basic auth: open");
      auto ask = [&](const json &q) {
        wc.messages.clear();
        std::string s = q.dump();
        mg_ws_send(wcon, s.data(), s.size(), WEBSOCKET_OP_TEXT);
        pollUntil(&mgr, 2000, [&] { return !wc.messages.empty(); });
        return wc.messages.empty() ? json() : json::parse(wc.messages[0]);
      };
      if (wc.bOpen) {
        json a = ask({ { "cmd", "get" }, { "name", "note" } });
        check((a["ok"] == true) && (a["variable"]["value"] == "hello, world"), "Websocket: get the created variable");
        ask({ { "cmd", "subscribe" } }); // all: also created and deleted
        tc.data.clear();
        a = ask({ { "cmd", "set" }, { "name", "note" }, { "value", "changed" } });
        pollUntil(&mgr, 2000, [&] { return std::string::npos != tc.data.find("\r\n"); });
        check((a["ok"] == true) && (0 == tc.data.rfind("AUTO note,CHANGE,\"changed\",20", 0)),
              "Text client gets AUTO note,CHANGE when the websocket client writes: " + tc.data.substr(0, 60));

        // A text command over the websocket
        wc.messages.clear();
        mg_ws_send(wcon, "READ setpoint", 13, WEBSOCKET_OP_TEXT);
        pollUntil(&mgr, 2000, [&] { return !wc.messages.empty(); });
        check(!wc.messages.empty() && ("21\r\n+OK - Success." == wc.messages[0]), "Websocket: a text command");
      }

      // Timer report over the text interface
      check("+OK - Success.\r\n" == cmd("AUTO setpoint,TIMER,1"), "Text: AUTO setpoint,TIMER,1");
      tc.data.clear();
      pollUntil(&mgr, 3000, [&] { return std::string::npos != tc.data.find("AUTO setpoint,TIMER,21,"); });
      check(std::string::npos != tc.data.find("AUTO setpoint,TIMER,21,"), "Text: timer report of setpoint");
      cmd("AUTO setpoint,TIMER,0");

      // Delete: the websocket client subscribed to all hears of it
      wc.messages.clear();
      check("+OK - Success.\r\n" == cmd("CREATE temp2,no,float"), "Text: CREATE a non-persistent float");
      check("+OK - Success.\r\n" == cmd("DELETE temp2"), "Text: DELETE it");
      pollUntil(&mgr, 2000, [&] { return wc.messages.size() >= 2; });
      bool sawCreated = false, sawDeleted = false;
      for (const auto &m : wc.messages) {
        json j     = json::parse(m);
        sawCreated = sawCreated || (("created" == j["event"]) && ("temp2" == j["variable"]["name"]));
        sawDeleted = sawDeleted || (("deleted" == j["event"]) && ("temp2" == j["name"]));
      }
      check(sawCreated && sawDeleted, "Websocket: created and deleted events");
      check(0 == cmd("DELETE setpoint").rfind("-OK - variable 'setpoint' is in the configuration", 0),
            "Text: configured variables can not be deleted");

      // A read only user
      tcpClient tr;
      mg_connection *rcon = mg_connect(&mgr, tcpUrl.c_str(), tcpHandler, &tr);
      pollUntil(&mgr, 2000, [&] { return std::string::npos != tr.data.find("\r\n"); });
      auto rcmd = [&](const std::string &line) {
        tr.data.clear();
        std::string s = line + "\r\n";
        mg_send(rcon, s.data(), s.size());
        pollUntil(&mgr, 2000, [&] { return std::string::npos != tr.data.find("OK"); });
        return tr.data;
      };
      rcmd("USER reader");
      check(0 == rcmd("PASS pw").rfind("+OK - Logged in (read)", 0), "Text: reader logs in");
      check(0 == rcmd("WRITE setpoint,1").rfind("-OK - permission denied", 0), "Text: reader can not write");

      // Three wrong passwords close the connection
      tcpClient tg;
      mg_connection *gcon = mg_connect(&mgr, tcpUrl.c_str(), tcpHandler, &tg);
      pollUntil(&mgr, 2000, [&] { return std::string::npos != tg.data.find("\r\n"); });
      std::string guesses = "USER admin\r\nPASS a\r\nUSER admin\r\nPASS b\r\nUSER admin\r\nPASS c\r\n";
      mg_send(gcon, guesses.data(), guesses.size());
      pollUntil(&mgr, 2000, [&] { return tg.bClosed; });
      check(tg.bClosed, "Text: closed after three wrong passwords");

      cmd("QUIT");
      pollUntil(&mgr, 2000, [&] { return tc.bClosed; });
      check(tc.bClosed, "Text: QUIT closes the connection");
      mg_mgr_free(&mgr);
      pClose(uh);

      // After a restart the persistent created variable is back
      uh = pOpen(ucfg.dump().c_str(), (const char *) g_guid);
      check(0 != uh, "VSCPOpen again");
      if (uh) {
        struct mg_mgr mgr2;
        mg_mgr_init(&mgr2);
        tcpClient t2;
        mg_connection *c2 = mg_connect(&mgr2, tcpUrl.c_str(), tcpHandler, &t2);
        pollUntil(&mgr2, 2000, [&] { return std::string::npos != t2.data.find("\r\n"); });
        std::string s = "USER admin\r\nPASS secret\r\nREAD note\r\nREAD temp2\r\n";
        t2.data.clear();
        mg_send(c2, s.data(), s.size());
        pollUntil(&mgr2, 2000, [&] { return std::string::npos != t2.data.find("no variable 'temp2'"); });
        check(std::string::npos != t2.data.find("\"changed\"\r\n+OK - Success.\r\n"),
              "After a restart the persistent created variable has its value");
        check(std::string::npos != t2.data.find("-OK - no variable 'temp2'"),
              "After a restart the non-persistent created variable is gone");
        mg_mgr_free(&mgr2);
        pClose(uh);
      }
    }

    // A users file that can not be read is refused
    json badUsers          = ucfg;
    badUsers["path-users"] = (udir / "missing.json").generic_string();
    check(0 == pOpen(badUsers.dump().c_str(), (const char *) g_guid), "Refused: a users file that is missing");

    std::error_code uec;
    std::filesystem::remove_all(udir, uec);
  }

  // ---- Configurations that are refused ----
  for (const char *bad : {
         "{ \"variables\" : [ { \"name\" : \"a\", \"type\" : \"float\", \"report\" : { \"type\" : 6 } } ] }",
         "{ \"variables\" : [ { \"name\" : \"a\", \"type\" : \"float\", \"report\" : { \"class\" : 20, \"type\" : 6, \"interval\" : 1 } } ] }",
         "{ \"save-interval\" : \"often\", \"variables\" : [ { \"name\" : \"a\", \"type\" : \"float\" } ] }",
         "{ \"mdf-url\" : \"https://example.com/a/very/long/path/to/the/mdf.xml\", \"variables\" : [ { \"name\" : \"a\", \"type\" : \"float\" } ] }" }) {
    json j                = json::parse(bad);
    j["persistence-path"] = "";
    j["logging"]          = { { "console-enable-log", false } };
    check(0 == pOpen(j.dump().c_str(), (const char *) g_guid), std::string("Refused: ") + bad);
  }
  check(CANAL_ERROR_PARAMETER == pClose(12345), "VSCPClose with a bad handle");

  std::error_code ec;
  std::filesystem::remove_all(dir, ec);

  printf("\n%d passed, %d failed\n", g_passed, g_failed);
  return g_failed ? 1 : 0;
}
