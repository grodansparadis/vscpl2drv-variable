// variable.cpp
//
// The variable driver: a Level II node whose registers are variables that
// measurement (and other) events update.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2027 Ake Hedman and contributors, the VSCP project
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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <canal.h>
#include <vscp-class.h>
#include <vscp-type.h>
#include <vscp.h>

#include <spdlog/async.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include "variable.h"
#include "version.h"

using json = nlohmann::json;

// The driver's logger is the default spdlog logger of the library. When an
// instance is closed it is replaced by one without sinks, so a later
// instance in the same process can log and set up its own.
static void
releaseLogger(void)
{
  spdlog::drop("logger");
  spdlog::drop("vscpl2drv-variable-idle");
  spdlog::set_default_logger(std::make_shared<spdlog::logger>("vscpl2drv-variable-idle"));
}

static double
nowSeconds(void)
{
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

static int64_t
nowUtc(void)
{
  return static_cast<int64_t>(time(nullptr));
}

// A boolean, also written as "true"/"false"
static bool
readBool(const json &j, const char *name, bool &value)
{
  if (!j.contains(name)) {
    return false;
  }
  const json &v = j[name];
  if (v.is_boolean()) {
    value = v.get<bool>();
    return true;
  }
  if (v.is_string() && (("true" == v.get<std::string>()) || ("false" == v.get<std::string>()))) {
    value = ("true" == v.get<std::string>());
    return true;
  }
  spdlog::error("ReadConfig: '{}' must be true or false. The default is used.", name);
  return false;
}

// A whole number 0-max, also written as a string
static bool
readUnsigned(const json &j, const char *name, uint64_t max, uint64_t &value)
{
  if (!j.contains(name)) {
    return true;
  }
  const json &v = j[name];
  try {
    double d = v.is_string() ? std::stod(v.get<std::string>()) : v.get<double>();
    if ((d >= 0) && (d <= static_cast<double>(max)) && (d == std::floor(d))) {
      value = static_cast<uint64_t>(d);
      return true;
    }
  }
  catch (...) {
  }
  spdlog::critical("ReadConfig: '{}' must be a whole number 0-{}.", name, max);
  return false;
}

static int
logLevel(const std::string &str, int def)
{
  if (str.find("off") != std::string::npos) {
    return spdlog::level::off;
  }
  if (str.find("crit") != std::string::npos) {
    return spdlog::level::critical;
  }
  if (str.find("err") != std::string::npos) {
    return spdlog::level::err;
  }
  if (str.find("warn") != std::string::npos) {
    return spdlog::level::warn;
  }
  if (str.find("info") != std::string::npos) {
    return spdlog::level::info;
  }
  if (str.find("debug") != std::string::npos) {
    return spdlog::level::debug;
  }
  if (str.find("trace") != std::string::npos) {
    return spdlog::level::trace;
  }
  return def;
}

static uint32_t
readU32(const uint8_t *p)
{
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

static void
appendU32(std::vector<uint8_t> &v, uint32_t value)
{
  v.push_back((value >> 24) & 0xff);
  v.push_back((value >> 16) & 0xff);
  v.push_back((value >> 8) & 0xff);
  v.push_back(value & 0xff);
}

static void
appendU16(std::vector<uint8_t> &v, uint16_t value)
{
  v.push_back((value >> 8) & 0xff);
  v.push_back(value & 0xff);
}

///////////////////////////////////////////////////////////////////////////////
// Constructor / destructor
//

CVariableDrv::CVariableDrv(void)
{
  m_bDebug       = false;
  m_maxQueueSize = VARIABLE_MAX_QUEUE;
#ifdef _WIN32
  m_persistencePath = "C:/ProgramData/vscp/vscpl2drv-variable/variables.json";
#elif defined(__APPLE__)
  m_persistencePath = "/usr/local/var/lib/vscp/vscpl2drv-variable/variables.json";
#else
  m_persistencePath = "/var/lib/vscp/vscpl2drv-variable/variables.json";
#endif
  m_saveInterval      = 0;
  m_heartbeatInterval = 60;
  m_nodeName          = "vscpl2drv-variable";
  m_manufacturerId    = 0;
  m_subDeviceId       = 0;
  memset(m_guid, 0, sizeof(m_guid));

  m_bConsoleLogEnable = true;
  m_consoleLogLevel   = spdlog::level::info;
  m_consoleLogPattern = "[vscpl2drv-variable %c] [%^%l%$] %v";
  m_bFileLogEnable    = false;
  m_fileLogLevel      = spdlog::level::info;
  m_fileLogPattern    = "[vscpl2drv-variable %c] [%^%l%$] %v";
#ifdef _WIN32
  m_fileLogPath = "vscpl2drv-variable.log";
#else
  m_fileLogPath = "/var/log/vscp/vscpl2drv-variable.log";
#endif
  m_fileLogMaxSize  = 5242880;
  m_fileLogMaxFiles = 7;

  m_bWsRunning    = false;
  m_bQuit         = false;
  m_dropped       = 0;
  m_lastHeartbeat = 0;
  m_lastSave      = 0;
  m_bStoreReady   = false;

  if (nullptr == spdlog::thread_pool()) {
    spdlog::init_thread_pool(8192, 1);
  }
}

CVariableDrv::~CVariableDrv(void)
{
  close();
  for (auto *q : { &m_receiveQueue, &m_hostQueue }) {
    while (!q->empty()) {
      vscpEvent *pEvent = q->front();
      q->pop_front();
      delete[] pEvent->pdata;
      delete pEvent;
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// open / close
//

int
CVariableDrv::open(const std::string &config, const uint8_t *pguid)
{
  if (nullptr != pguid) {
    memcpy(m_guid, pguid, 16);
  }

  int rv = loadConfig(config);
  if (VSCP_ERROR_SUCCESS != rv) {
    releaseLogger();
    return rv;
  }

  std::string err;
  if (!m_store.configure(m_config, err)) {
    spdlog::critical("Invalid variable configuration: {}", err);
    releaseLogger();
    return VSCP_ERROR_PARAMETER;
  }

  // Reports
  if (m_config.contains("variables") && m_config["variables"].is_array()) {
    for (const json &jv : m_config["variables"]) {
      if (!jv.is_object() || !jv.contains("report")) {
        continue;
      }
      reportState r;
      r.name   = jv.value("name", "");
      auto var = m_store.get(r.name);
      if (var && !var->value.isNumeric()) {
        spdlog::critical("Variable '{}': a {} variable can not be reported as a measurement", r.name,
                         vscpvar::varTypeName(var->value.type()));
        releaseLogger();
        return VSCP_ERROR_PARAMETER;
      }
      if (!parseReport(jv["report"], r.cfg, err)) {
        spdlog::critical("Variable '{}': report: {}", r.name, err);
        releaseLogger();
        return VSCP_ERROR_PARAMETER;
      }
      if (jv["report"].contains("max-age") && !parseSeconds(jv["report"]["max-age"], r.maxAge)) {
        spdlog::critical("Variable '{}': report: 'max-age' must be a time like \"10m\" or seconds", r.name);
        releaseLogger();
        return VSCP_ERROR_PARAMETER;
      }
      m_reports.push_back(r);
    }
  }

  vscpvar::NodeInfo info;
  memcpy(info.guid, m_guid, 16);
  info.name             = m_nodeName;
  info.mdfUrl           = m_mdfUrl;
  info.manufacturerId   = m_manufacturerId;
  info.subDeviceId      = m_subDeviceId;
  info.firmwareMajor    = VSCPL2DRV_VARIABLE_MAJOR_VERSION % 100;
  info.firmwareMinor    = VSCPL2DRV_VARIABLE_MINOR_VERSION;
  info.firmwareSubMinor = VSCPL2DRV_VARIABLE_PATCH_VERSION % 256;
  info.version          = VSCPL2DRV_VARIABLE_DISPLAY_VERSION;
  m_store.setNodeInfo(info);

  // Restore persistent variables
  if (!m_persistencePath.empty()) {
    if (m_store.load(m_persistencePath, err)) {
      spdlog::info("Restored the persistent variables from {}", m_persistencePath);
    }
    else {
      spdlog::info("Persistent variables not restored ({}): the defaults are used.", err);
    }
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(m_persistencePath).parent_path();
    if (!dir.empty() && !std::filesystem::exists(dir, ec)) {
      std::filesystem::create_directories(dir, ec);
      if (ec) {
        spdlog::error("Can not make the folder '{}' for the persistent variables: {}", dir.string(), ec.message());
      }
    }
  }

  // The MDF can also be written to a file
  if (!m_mdfPath.empty()) {
    std::ofstream out(m_mdfPath, std::ios::trunc);
    if (out.is_open()) {
      out << m_store.mdf();
      spdlog::info("MDF written to {}", m_mdfPath);
    }
    else {
      spdlog::error("Unable to write the MDF to {}", m_mdfPath);
    }
  }

  m_bStoreReady = true;
  m_store.setChangeListener([this](const vscpvar::Variable &var, bool changed) { onChange(var, changed); });
  m_store.setStructureListener([this](const vscpvar::Variable &var, bool created) {
    if (m_bWsRunning) {
      m_ws.onStructure(var, created);
    }
    if (var.persistent) {
      m_bSaveSoon = true; // The worker saves (the store lock is held here)
    }
  });

  auto failInterfaces = [this](int rv) {
    m_store.setChangeListener(nullptr);
    m_store.setStructureListener(nullptr);
    m_bStoreReady = false;
    releaseLogger();
    return rv;
  };

  // Optional websocket and text interfaces
  if (!m_wsConfig.parse(m_config, err) || !m_tcpConfig.parse(m_config, err)) {
    spdlog::critical("{}", err);
    return failInterfaces(VSCP_ERROR_PARAMETER);
  }
  if (!m_pathUsers.empty()) {
    if (!m_users.load(m_pathUsers, err)) {
      spdlog::critical("Users: {}", err);
      return failInterfaces(VSCP_ERROR_PARAMETER);
    }
    spdlog::info("Read {} users from {}", m_users.size(), m_pathUsers);
  }
  if (m_wsConfig.enable || m_tcpConfig.enable) {
    if (!m_ws.start(m_wsConfig, m_tcpConfig, &m_users, &m_store, err)) {
      spdlog::critical("Websocket/text interface: {}", err);
      return failInterfaces(VSCP_ERROR_INIT_FAIL);
    }
    m_bWsRunning = true;
  }

  double now = nowSeconds();
  for (reportState &r : m_reports) {
    r.next = now + r.cfg.interval;
  }

  m_bQuit = false;
  try {
    m_thread = std::thread(&CVariableDrv::worker, this);
  }
  catch (...) {
    spdlog::critical("Unable to start the worker thread.");
    m_bWsRunning = false;
    m_ws.stop();
    m_store.setChangeListener(nullptr);
    m_store.setStructureListener(nullptr);
    m_bStoreReady = false;
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  spdlog::info("{} variables, register space 0x00000000-0x{:08X}, {} reported.",
               m_store.size(),
               m_store.registerEnd(),
               m_reports.size());
  return VSCP_ERROR_SUCCESS;
}

void
CVariableDrv::close(void)
{
  if (!m_thread.joinable()) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(m_mutexHost);
    m_bQuit = true;
  }
  m_cvHost.notify_all();
  m_thread.join();

  // No more writes from websocket clients
  m_bWsRunning = false;
  m_ws.stop();
  m_store.setChangeListener(nullptr);
  m_store.setStructureListener(nullptr);

  if (m_bStoreReady) {
    savePersistent();
    m_bStoreReady = false;
  }

  spdlog::info("Driver closed.");
  spdlog::default_logger()->flush();
  releaseLogger();
}

///////////////////////////////////////////////////////////////////////////////
// loadConfig
//

int
CVariableDrv::loadConfig(const std::string &config)
{
  std::string str = config;
  str.erase(0, str.find_first_not_of(" \t\r\n"));
  if (str.empty()) {
    spdlog::critical("No configuration given.");
    return VSCP_ERROR_PARAMETER;
  }
  try {
    if ('{' == str[0]) {
      m_config = json::parse(str);
    }
    else {
      std::ifstream in(str);
      if (!in.is_open()) {
        spdlog::critical("Can not open the configuration file '{}'.", str);
        return VSCP_ERROR_PARAMETER;
      }
      in >> m_config;
    }
  }
  catch (const std::exception &ex) {
    spdlog::critical("Failed to parse the JSON configuration: {}", ex.what());
    return VSCP_ERROR_PARSING;
  }
  if (!m_config.is_object()) {
    spdlog::critical("The configuration must be a JSON object.");
    return VSCP_ERROR_PARSING;
  }
  const json &j = m_config;

  if (j.contains("logging") && j["logging"].is_object()) {
    const json &jl = j["logging"];
    readBool(jl, "console-enable-log", m_bConsoleLogEnable);
    if (jl.contains("console-log-level") && jl["console-log-level"].is_string()) {
      m_consoleLogLevel = logLevel(jl["console-log-level"].get<std::string>(), m_consoleLogLevel);
    }
    if (jl.contains("console-pattern") && jl["console-pattern"].is_string()) {
      m_consoleLogPattern = jl["console-pattern"].get<std::string>();
    }
    readBool(jl, "file-enable-log", m_bFileLogEnable);
    if (jl.contains("file-log-level") && jl["file-log-level"].is_string()) {
      m_fileLogLevel = logLevel(jl["file-log-level"].get<std::string>(), m_fileLogLevel);
    }
    if (jl.contains("file-pattern") && jl["file-pattern"].is_string()) {
      m_fileLogPattern = jl["file-pattern"].get<std::string>();
    }
    if (jl.contains("file-path") && jl["file-path"].is_string()) {
      m_fileLogPath = jl["file-path"].get<std::string>();
    }
    uint64_t n = m_fileLogMaxSize;
    if (readUnsigned(jl, "file-max-size", 0xFFFFFFFF, n) && (n > 0)) {
      m_fileLogMaxSize = n;
    }
    n = m_fileLogMaxFiles;
    if (readUnsigned(jl, "file-max-files", 1000, n) && (n > 0)) {
      m_fileLogMaxFiles = n;
    }
  }
  setupLogger();

  readBool(j, "debug", m_bDebug);
  if (m_bDebug) {
    spdlog::default_logger()->set_level(spdlog::level::debug);
  }

  uint64_t n = m_maxQueueSize;
  if (!readUnsigned(j, "max-queue-size", 10000000, n)) {
    return VSCP_ERROR_PARAMETER;
  }
  m_maxQueueSize = std::max<uint64_t>(n, 1);

  if (j.contains("persistence-path")) {
    if (!j["persistence-path"].is_string()) {
      spdlog::critical("ReadConfig: 'persistence-path' must be a path (\"\" to keep nothing).");
      return VSCP_ERROR_PARAMETER;
    }
    m_persistencePath = j["persistence-path"].get<std::string>();
  }

  // Users of the websocket and text interfaces (the users file of the VSCP
  // server drivers can be used)
  m_pathUsers.clear();
  if (j.contains("path-users")) {
    if (!j["path-users"].is_string()) {
      spdlog::critical("ReadConfig: 'path-users' must be the path of a users file (\"\" for no login).");
      return VSCP_ERROR_PARAMETER;
    }
    m_pathUsers = j["path-users"].get<std::string>();
  }
  if (j.contains("save-interval") && !parseSeconds(j["save-interval"], m_saveInterval)) {
    spdlog::critical("ReadConfig: 'save-interval' must be a time like \"10m\" or seconds (0: only at close).");
    return VSCP_ERROR_PARAMETER;
  }
  if (j.contains("heartbeat-interval") && !parseSeconds(j["heartbeat-interval"], m_heartbeatInterval)) {
    spdlog::critical("ReadConfig: 'heartbeat-interval' must be a time like \"60s\" or seconds (0: none).");
    return VSCP_ERROR_PARAMETER;
  }
  if (j.contains("name") && j["name"].is_string()) {
    m_nodeName = j["name"].get<std::string>();
    if (m_nodeName.size() > 64) {
      spdlog::warn("ReadConfig: 'name' is longer than 64 bytes and is cut.");
      m_nodeName.resize(64);
    }
  }
  if (j.contains("mdf-url") && j["mdf-url"].is_string()) {
    m_mdfUrl = j["mdf-url"].get<std::string>();
    if (m_mdfUrl.size() > 32) {
      spdlog::critical("ReadConfig: 'mdf-url' can be at most 32 characters.");
      return VSCP_ERROR_PARAMETER;
    }
  }
  if (j.contains("mdf-path") && j["mdf-path"].is_string()) {
    m_mdfPath = j["mdf-path"].get<std::string>();
  }
  uint64_t id = m_manufacturerId;
  if (!readUnsigned(j, "manufacturer-id", 0xFFFFFFFF, id)) {
    return VSCP_ERROR_PARAMETER;
  }
  m_manufacturerId = static_cast<uint32_t>(id);
  id               = m_subDeviceId;
  if (!readUnsigned(j, "sub-device-id", 0xFFFFFFFF, id)) {
    return VSCP_ERROR_PARAMETER;
  }
  m_subDeviceId = static_cast<uint32_t>(id);
  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// setupLogger
//

void
CVariableDrv::setupLogger(void)
{
  std::vector<spdlog::sink_ptr> sinks;

  auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
  console_sink->set_level(m_bConsoleLogEnable ? static_cast<spdlog::level::level_enum>(m_consoleLogLevel)
                                              : spdlog::level::off);
  console_sink->set_pattern(m_consoleLogPattern);
  sinks.push_back(console_sink);

  // The file sink only when it is used: creating it creates the file
  if (m_bFileLogEnable) {
    try {
      auto file_sink =
        std::make_shared<spdlog::sinks::rotating_file_sink_mt>(m_fileLogPath, m_fileLogMaxSize, m_fileLogMaxFiles);
      file_sink->set_level(static_cast<spdlog::level::level_enum>(m_fileLogLevel));
      file_sink->set_pattern(m_fileLogPattern);
      sinks.push_back(file_sink);
    }
    catch (const std::exception &ex) {
      console_sink->set_level(spdlog::level::info);
      fprintf(stderr, "[vscpl2drv-variable] Can not open the log file '%s': %s\n", m_fileLogPath.c_str(), ex.what());
    }
  }

  auto logger = std::make_shared<spdlog::async_logger>("logger",
                                                       sinks.begin(),
                                                       sinks.end(),
                                                       spdlog::thread_pool(),
                                                       spdlog::async_overflow_policy::block);
  logger->set_level(spdlog::level::trace);
  spdlog::drop("logger");
  spdlog::register_logger(logger);
  spdlog::set_default_logger(logger);
  spdlog::flush_every(std::chrono::seconds(5));
}

///////////////////////////////////////////////////////////////////////////////
// eventFromHost / worker
//

void
CVariableDrv::eventFromHost(const vscpEvent *pEvent)
{
  vscpEvent *pCopy = new vscpEvent;
  *pCopy           = *pEvent;
  pCopy->pdata     = nullptr;
  if (pEvent->pdata && pEvent->sizeData) {
    pCopy->pdata = new uint8_t[pEvent->sizeData];
    memcpy(pCopy->pdata, pEvent->pdata, pEvent->sizeData);
  }
  else {
    pCopy->sizeData = 0;
  }
  {
    std::lock_guard<std::mutex> lock(m_mutexHost);
    if (m_hostQueue.size() < m_maxQueueSize) {
      m_hostQueue.push_back(pCopy);
      pCopy = nullptr;
    }
    else {
      m_dropped++;
    }
  }
  if (pCopy) {
    delete[] pCopy->pdata;
    delete pCopy;
    return;
  }
  m_cvHost.notify_one();
}

void
CVariableDrv::worker(void)
{
  for (;;) {
    std::deque<vscpEvent *> events;
    bool bQuit;
    {
      std::unique_lock<std::mutex> lock(m_mutexHost);
      m_cvHost.wait_for(lock, std::chrono::milliseconds(20), [this] { return m_bQuit || !m_hostQueue.empty(); });
      events.swap(m_hostQueue);
      bQuit = m_bQuit;
    }
    for (vscpEvent *pEvent : events) {
      if (!bQuit) {
        handleHostEvent(pEvent);
      }
      delete[] pEvent->pdata;
      delete pEvent;
    }
    if (bQuit) {
      break;
    }
    doPeriodicWork();
    if (m_dropped) {
      spdlog::warn("{} events were dropped: the driver could not keep up.", m_dropped);
      m_dropped = 0;
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// Reports
//

void
CVariableDrv::sendReport(reportState &r, double value, double now)
{
  std::vector<uint8_t> data;
  std::string err;
  if (!encodeReport(r.cfg, value, data, err)) {
    if (err != r.lastError) {
      spdlog::warn("Variable '{}' is not reported: {}", r.name, err);
      r.lastError = err;
    }
    return;
  }
  r.lastError.clear();
  r.lastSent = now;
  sendEvent(r.cfg.vscpClass, r.cfg.vscpType, data, r.cfg.priority);
  spdlog::trace("Reported '{}' = {}", r.name, value);
}

// The store calls this with its lock held: it must not call the store
void
CVariableDrv::onChange(const vscpvar::Variable &var, bool changed)
{
  if (m_bWsRunning) {
    m_ws.onUpdate(var, changed);
  }
  if (!changed || m_reports.empty()) {
    return;
  }
  double now = nowSeconds();
  std::lock_guard<std::mutex> lock(m_mutexReports);
  for (reportState &r : m_reports) {
    if (!r.cfg.bOnChange || (r.name != var.name)) {
      continue;
    }
    if ((r.lastSent < 0) || ((now - r.lastSent) >= r.cfg.minInterval)) {
      r.bPending = false;
      sendReport(r, var.value.toDouble(), now);
    }
    else {
      r.bPending = true; // Sent by the worker when min-interval has passed
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// doPeriodicWork
//

void
CVariableDrv::doPeriodicWork(void)
{
  int64_t nowSec = nowUtc();
  double now     = nowSeconds();

  m_store.tick(nowSec);

  // Reports that are due. The store is read without the report lock: the
  // store calls onChange (which takes it) with its own lock held.
  std::vector<std::string> due;
  {
    std::lock_guard<std::mutex> lock(m_mutexReports);
    for (const reportState &r : m_reports) {
      bool bTimed   = (r.cfg.interval > 0) && (now >= r.next);
      bool bChanged = r.bPending && ((now - r.lastSent) >= r.cfg.minInterval);
      if (bTimed || bChanged) {
        due.push_back(r.name);
      }
    }
  }
  for (const std::string &name : due) {
    std::optional<vscpvar::Variable> var = m_store.get(name);
    std::lock_guard<std::mutex> lock(m_mutexReports);
    for (reportState &r : m_reports) {
      if (r.name != name) {
        continue;
      }
      bool bTimed = (r.cfg.interval > 0) && (now >= r.next);
      if (bTimed) {
        // The next one on the same beat; skip beats that were missed
        r.next += r.cfg.interval * std::max(1.0, std::floor((now - r.next) / r.cfg.interval) + 1);
      }
      r.bPending = false;
      if (!var) {
        continue;
      }
      // The store keeps whole seconds: compare whole seconds
      if ((r.maxAge > 0) && ((0 == var->lastUpdate) || (static_cast<double>(nowSec - var->lastUpdate) > r.maxAge))) {
        continue; // Nothing new for too long: the value is not sent
      }
      sendReport(r, var->value.toDouble(), now);
    }
  }

  if ((m_heartbeatInterval > 0) && ((now - m_lastHeartbeat) >= m_heartbeatInterval)) {
    m_lastHeartbeat = now;
    sendHeartbeat();
  }

  if (0 == m_lastSave) {
    m_lastSave = now;
  }
  if ((m_saveInterval > 0) && ((now - m_lastSave) >= m_saveInterval)) {
    m_lastSave = now;
    savePersistent();
  }
  else if (m_bSaveSoon.exchange(false)) {
    // A persistent variable was created or deleted
    savePersistent();
  }
}

bool
CVariableDrv::savePersistent(void)
{
  if (m_persistencePath.empty()) {
    return true;
  }
  std::string err;
  if (!m_store.save(m_persistencePath, err)) {
    spdlog::error("{}", err);
    return false;
  }
  spdlog::debug("Persistent variables saved to {}", m_persistencePath);
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// Events to the host
//

void
CVariableDrv::sendEvent(uint16_t vscpClass, uint16_t vscpType, const std::vector<uint8_t> &data, int priority)
{
  vscpEvent *pev = new vscpEvent;
  memset(pev, 0, sizeof(vscpEvent));
  pev->head       = static_cast<uint16_t>((priority & 7) << 5);
  pev->vscp_class = vscpClass;
  pev->vscp_type  = vscpType;
  memcpy(pev->GUID, m_guid, 16);

  time_t tt = time(nullptr);
  struct tm tmv;
#ifdef _WIN32
  gmtime_s(&tmv, &tt);
#else
  gmtime_r(&tt, &tmv);
#endif
  pev->year      = static_cast<uint16_t>(tmv.tm_year + 1900);
  pev->month     = static_cast<uint8_t>(tmv.tm_mon + 1);
  pev->day       = static_cast<uint8_t>(tmv.tm_mday);
  pev->hour      = static_cast<uint8_t>(tmv.tm_hour);
  pev->minute    = static_cast<uint8_t>(tmv.tm_min);
  pev->second    = static_cast<uint8_t>(tmv.tm_sec);
  pev->timestamp = static_cast<uint32_t>(
    std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());

  size_t size   = std::min<size_t>(data.size(), VSCP_LEVEL2_MAXDATA);
  pev->sizeData = static_cast<uint16_t>(size);
  if (size) {
    pev->pdata = new uint8_t[size];
    memcpy(pev->pdata, data.data(), size);
  }
  addToReceiveQueue(pev);
}

void
CVariableDrv::sendLevel2(uint16_t vscpType, const std::vector<uint8_t> &data)
{
  sendEvent(VSCP_CLASS2_PROTOCOL, vscpType, data);
}

// CLASS2.PROTOCOL, Type=3: start register (4 bytes) followed by the data,
// split in frames of max 508 bytes
void
CVariableDrv::sendReadWriteResponse(uint32_t address, const std::vector<uint8_t> &data)
{
  const size_t maxChunk = VSCP_LEVEL2_MAXDATA - 4;
  size_t pos            = 0;
  do {
    size_t n = std::min(maxChunk, data.size() - pos);
    std::vector<uint8_t> frame;
    appendU32(frame, address + static_cast<uint32_t>(pos));
    frame.insert(frame.end(), data.begin() + pos, data.begin() + pos + n);
    sendLevel2(VSCP2_TYPE_PROTOCOL_READ_WRITE_RESPONSE, frame);
    pos += n;
  } while (pos < data.size());
}

// CLASS2.PROTOCOL, Type=32: GUID (16 bytes) + MDF URL (32 bytes)
void
CVariableDrv::sendWhoIsThereResponse(void)
{
  std::vector<uint8_t> data(m_guid, m_guid + 16);
  for (size_t i = 0; i < 32; i++) {
    data.push_back((i < m_mdfUrl.size()) ? static_cast<uint8_t>(m_mdfUrl[i]) : 0);
  }
  sendLevel2(VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE, data);
}

// CLASS2.PROTOCOL, Type=36: index (2 bytes), number of frames (2 bytes), MDF data (max 508 bytes)
void
CVariableDrv::sendEmbeddedMdf(void)
{
  const std::string mdf = m_store.mdf();
  const size_t chunk    = VSCP_LEVEL2_MAXDATA - 4;
  size_t frames         = (mdf.size() + chunk - 1) / chunk;
  if (frames > 0xffff) {
    spdlog::error("The MDF is too large to send embedded ({} bytes).", mdf.size());
    sendLevel2(VSCP2_TYPE_PROTOCOL_GET_EMBEDDED_MDF_RESPONSE, std::vector<uint8_t>());
    return;
  }
  for (size_t idx = 0; idx < frames; idx++) {
    std::vector<uint8_t> data;
    appendU16(data, static_cast<uint16_t>(idx));
    appendU16(data, static_cast<uint16_t>(frames));
    size_t start = idx * chunk;
    size_t n     = std::min(chunk, mdf.size() - start);
    data.insert(data.end(), mdf.begin() + start, mdf.begin() + start + n);
    sendLevel2(VSCP2_TYPE_PROTOCOL_GET_EMBEDDED_MDF_RESPONSE, data);
  }
}

// CLASS2.INFORMATION, Type=2: node name (max 64 bytes)
void
CVariableDrv::sendHeartbeat(void)
{
  std::vector<uint8_t> data(m_nodeName.begin(), m_nodeName.begin() + std::min<size_t>(m_nodeName.size(), 64));
  sendEvent(VSCP_CLASS2_INFORMATION, VSCP2_TYPE_INFORMATION_HEART_BEAT, data);
}

///////////////////////////////////////////////////////////////////////////////
// handleLevel1Protocol
//
// The Level I protocol requests a Level II node answers with CLASS2.PROTOCOL
// events. pdata/size is the event data without the GUID of
// CLASS2.LEVEL1.PROTOCOL; bAddressed is true if that GUID is ours.
//

void
CVariableDrv::handleLevel1Protocol(uint16_t vscpType, const uint8_t *pdata, size_t size, bool bAddressed)
{
  // The Level II "midway" form of the requests carries our GUID in the data
  bool bForUs = bAddressed || ((size >= 16) && (0 == memcmp(pdata, m_guid, 16)));

  switch (vscpType) {

    case VSCP_TYPE_PROTOCOL_WHO_IS_THERE: {
      // No data, 0xff or 0xffff means all nodes. A Level II node has no
      // nickname, so it only answers those (or a request addressed to it).
      bool bAll = (0 == size) || ((1 == size) && (0xff == pdata[0])) ||
                  ((size >= 2) && (0xff == pdata[0]) && (0xff == pdata[1]));
      if (bAll || bForUs) {
        sendWhoIsThereResponse();
      }
      break;
    }

    case VSCP_TYPE_PROTOCOL_GET_MATRIX_INFO:
      if (bForUs) {
        // CLASS2.PROTOCOL, Type=34: GUID, row size, rows, start. No DM.
        std::vector<uint8_t> data(m_guid, m_guid + 16);
        data.push_back(0);
        data.push_back(0);
        appendU32(data, 0);
        sendLevel2(VSCP2_TYPE_PROTOCOL_GET_MATRIX_INFO_RESPONSE, data);
      }
      break;

    case VSCP_TYPE_PROTOCOL_GET_EMBEDDED_MDF:
      if (bForUs) {
        sendEmbeddedMdf();
      }
      break;

    case VSCP_TYPE_PROTOCOL_GET_EVENT_INTEREST:
      if (bForUs) {
        // CLASS2.PROTOCOL, Type=41: class/type pairs, max 128 per frame.
        // The node always takes the protocol classes.
        std::vector<std::pair<uint16_t, uint16_t>> list = m_store.eventInterest();
        list.emplace_back(VSCP_CLASS1_PROTOCOL, 0);
        list.emplace_back(VSCP_CLASS2_LEVEL1_PROTOCOL, 0);
        list.emplace_back(VSCP_CLASS2_PROTOCOL, 0);
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());

        const size_t perFrame = VSCP_LEVEL2_MAXDATA / 4;
        for (size_t i = 0; i < list.size(); i += perFrame) {
          std::vector<uint8_t> data;
          for (size_t j = i; (j < list.size()) && (j < i + perFrame); j++) {
            appendU16(data, list[j].first);
            appendU16(data, list[j].second);
          }
          sendLevel2(VSCP2_TYPE_PROTOCOL_GET_EVENT_INTEREST_RESPONSE, data);
        }
      }
      break;

    default:
      break;
  }
}

///////////////////////////////////////////////////////////////////////////////
// handleLevel2Protocol
//

void
CVariableDrv::handleLevel2Protocol(uint16_t vscpType, const uint8_t *pdata, size_t size)
{
  int64_t now = nowUtc();

  switch (vscpType) {

    case VSCP2_TYPE_PROTOCOL_READ_REGISTER: {
      // GUID (16), register (4), count (2)
      if ((size < 22) || (0 != memcmp(pdata, m_guid, 16))) {
        break;
      }
      uint32_t address = readU32(pdata + 16);
      uint16_t count   = static_cast<uint16_t>((pdata[20] << 8) | pdata[21]);
      sendReadWriteResponse(address, m_store.readRegisters(address, count));
      break;
    }

    case VSCP2_TYPE_PROTOCOL_WRITE_REGISTER: {
      // GUID (16), register (4), data
      if ((size < 21) || (0 != memcmp(pdata, m_guid, 16))) {
        break;
      }
      uint32_t address = readU32(pdata + 16);
      std::vector<uint8_t> data(pdata + 20, pdata + size);
      m_store.writeRegisters(address, data, now);
      sendReadWriteResponse(address, m_store.readRegisters(address, static_cast<uint16_t>(data.size())));
      break;
    }

    case VSCP2_TYPE_PROTOCOL_READ_REGISTER_DIRECT: {
      // register (4), count (2)
      if (size < 6) {
        break;
      }
      uint32_t address = readU32(pdata);
      uint16_t count   = static_cast<uint16_t>((pdata[4] << 8) | pdata[5]);
      sendReadWriteResponse(address, m_store.readRegisters(address, count));
      break;
    }

    case VSCP2_TYPE_PROTOCOL_WRITE_REGISTER_DIRECT: {
      // register (4), data
      if (size < 5) {
        break;
      }
      uint32_t address = readU32(pdata);
      std::vector<uint8_t> data(pdata + 4, pdata + size);
      m_store.writeRegisters(address, data, now);
      sendReadWriteResponse(address, m_store.readRegisters(address, static_cast<uint16_t>(data.size())));
      break;
    }

    default:
      break;
  }
}

///////////////////////////////////////////////////////////////////////////////
// handleHostEvent
//

void
CVariableDrv::handleHostEvent(const vscpEvent *pEvent)
{
  // Never act on our own events if the host sends them back
  if (0 == memcmp(pEvent->GUID, m_guid, 16)) {
    return;
  }

  if (m_bDebug) {
    spdlog::debug("Event from the host: class {} type {}, {} data bytes", pEvent->vscp_class, pEvent->vscp_type, pEvent->sizeData);
  }

  const uint8_t *pdata = pEvent->pdata;
  size_t size          = pdata ? pEvent->sizeData : 0;

  switch (pEvent->vscp_class) {

    case VSCP_CLASS1_PROTOCOL:
      handleLevel1Protocol(pEvent->vscp_type, pdata, size, false);
      return;

    case VSCP_CLASS2_LEVEL1_PROTOCOL:
      // The first 16 bytes is the GUID of the node the request is for
      if (size >= 16) {
        bool bAddressed = (0 == memcmp(pdata, m_guid, 16));
        if (bAddressed || (VSCP_TYPE_PROTOCOL_WHO_IS_THERE == pEvent->vscp_type)) {
          handleLevel1Protocol(pEvent->vscp_type, pdata + 16, size - 16, bAddressed);
        }
      }
      return;

    case VSCP_CLASS2_PROTOCOL:
      handleLevel2Protocol(pEvent->vscp_type, pdata, size);
      return;

    default:
      break;
  }

  size_t n = m_store.handleEvent(pEvent, nowUtc());
  if (n && m_bDebug) {
    spdlog::debug("The event updated {} variable{}.", n, (1 == n) ? "" : "s");
  }
}

///////////////////////////////////////////////////////////////////////////////
// addToReceiveQueue / readEvent
//

void
CVariableDrv::addToReceiveQueue(vscpEvent *pEvent)
{
  {
    std::lock_guard<std::mutex> lock(m_mutexReceive);
    if (m_receiveQueue.size() >= m_maxQueueSize) {
      spdlog::warn("The queue to the host is full ({} events): an event is dropped.", m_receiveQueue.size());
      delete[] pEvent->pdata;
      delete pEvent;
      return;
    }
    m_receiveQueue.push_back(pEvent);
  }
  m_cvReceive.notify_one();
}

int
CVariableDrv::readEvent(vscpEvent *pEvent, unsigned long timeout)
{
  std::unique_lock<std::mutex> lock(m_mutexReceive);
  if (!m_cvReceive.wait_for(lock, std::chrono::milliseconds(timeout), [this] { return !m_receiveQueue.empty(); })) {
    return CANAL_ERROR_TIMEOUT;
  }
  vscpEvent *pLocal = m_receiveQueue.front();
  m_receiveQueue.pop_front();
  lock.unlock();

  // The caller's event gets the data buffer
  *pEvent = *pLocal;
  delete pLocal;
  return CANAL_ERROR_SUCCESS;
}
