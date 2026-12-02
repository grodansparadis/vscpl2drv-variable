// variable.cpp:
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
// ----------------------------------------------------------------------------
//  The main driver class of the variable driver: configuration, the worker
//  thread and the Level II node (register access, who is there, embedded
//  MDF, event interest and heartbeat). The variables themselves live in
//  varstore.cpp.
// ----------------------------------------------------------------------------

#ifdef WIN32
#include "StdAfx.h"
#endif

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <vscp-class.h>
#include <vscp-type.h>
#include <vscp.h>
#include <vscphelper.h>

#include "spdlog/async.h"
#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"

#include "variable.h"
#include "version.h"

// The driver's logger is the default spdlog logger of the library. When an
// instance is closed it is replaced by one without sinks, so a later
// instance in the same process (a driver restart, a failed open followed by
// a new one) can log and set up its own. spdlog::shutdown() is not used: it
// would destroy the thread pool another instance may still use.
static void
releaseLogger(void)
{
  spdlog::drop("logger");
  spdlog::drop("vscpl2drv-variable-idle");
  spdlog::set_default_logger(std::make_shared<spdlog::logger>("vscpl2drv-variable-idle"));
}

// Forward declaration of worker thread
#ifdef WIN32
DWORD WINAPI
workerThread(LPVOID pData);
#else
void *
workerThread(void *pData);
#endif

////////////////////////////////////////////////////////////////////////////////
// Constructor
//

CVariableDrv::CVariableDrv(void)
{
  m_bQuit = false;

#ifdef WIN32
  // Initialize Windows sockets
  WSADATA wsaData;
  int iResult = WSAStartup(MAKEWORD(2, 2), &wsaData);
  if (iResult != 0) {
    spdlog::error("WSAStartup failed: {0}", iResult);
  }
#endif

  vscp_clearVSCPFilter(&m_rxfilter); // Accept all events

#ifdef WIN32
  m_workerThread = NULL;
#else
  m_workerThread = 0;
#endif
  m_bDebug       = false;
  m_bWriteEnable = false;
  m_maxQueueSize = MAX_ITEMS_IN_QUEUE;

// Initialise semaphores
#ifdef WIN32
  m_semSendQueue    = CreateSemaphore(NULL, 0, MAX_ITEMS_IN_QUEUE, NULL);
  m_semReceiveQueue = CreateSemaphore(NULL, 0, MAX_ITEMS_IN_QUEUE, NULL);
#else
  sem_init(&m_semSendQueue, 0, 0);
  sem_init(&m_semReceiveQueue, 0, 0);
#endif

  // Initialise mutexes
  pthread_mutex_init(&m_mutexSendQueue, NULL);
  pthread_mutex_init(&m_mutexReceiveQueue, NULL);

  // Setting up logging defaults
  m_bConsoleLogEnable = true;
  m_consoleLogLevel   = spdlog::level::info;
  m_consoleLogPattern = "[vscpl2drv-variable: %c] [%^%l%$] %v";

  m_bEnableFileLog = false;
  m_fileLogLevel   = spdlog::level::info;
  m_fileLogPattern = "[vscpl2drv-variable: %c] [%^%l%$] %v";
#ifdef WIN32
  m_path_to_log_file = "vscpl2drv-variable.log";
#else
  m_path_to_log_file = "/tmp/vscpl2drv-variable.log";
#endif
  m_max_log_size  = 5242880; // 5 MB
  m_max_log_files = 7;

  // Init logging pool
  if (nullptr == spdlog::thread_pool()) {
    spdlog::init_thread_pool(8192, 1);
  }

  // Flush log every five seconds
  spdlog::flush_every(std::chrono::seconds(5));

  ////////////////////////////////////////////////////////
  //      Log files are configured in doLoadConfig      //
  ////////////////////////////////////////////////////////

#ifdef WIN32
  m_persistencePath = "vscpl2drv-variable.json";
#else
  m_persistencePath = "/var/lib/vscp/vscpl2drv-variable/variables.json";
#endif
  m_saveInterval      = 0;
  m_heartbeatInterval = 60;
  m_nodeName          = "vscpl2drv-variable";
  m_manufacturerId    = 0;
  m_subDeviceId       = 0;
  m_lastHeartbeat     = 0;
  m_lastSave          = 0;
  m_bStoreReady       = false;
}

////////////////////////////////////////////////////////////////////////////////
// Destructor
//

CVariableDrv::~CVariableDrv(void)
{
  close();

#ifdef WIN32
  CloseHandle(m_semSendQueue);
  CloseHandle(m_semReceiveQueue);
#else
  sem_destroy(&m_semSendQueue);
  sem_destroy(&m_semReceiveQueue);
#endif

  pthread_mutex_destroy(&m_mutexSendQueue);
  pthread_mutex_destroy(&m_mutexReceiveQueue);

  // Clear send queue
  while (!m_sendQueue.empty()) {
    vscpEvent *pEvent = m_sendQueue.front();
    m_sendQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

  // Clear receive queue
  while (!m_receiveQueue.empty()) {
    vscpEvent *pEvent = m_receiveQueue.front();
    m_receiveQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

#ifdef WIN32
  // Cleanup Windows sockets
  WSACleanup();
#endif
}

////////////////////////////////////////////////////////////////////////////////
// open
//

int
CVariableDrv::open(std::string &path, const uint8_t *pguid)
{
  int rv;

  // Must have a valid GUID
  if (NULL == pguid) {
    return VSCP_ERROR_PARAMETER;
  }

  // Set GUID
  m_guid.getFromArray(pguid);

  // Save path for config file
  m_path = path;

  // Read configuration file
  if (VSCP_ERROR_SUCCESS != (rv = doLoadConfig(path))) {
    spdlog::error("[vscpl2drv-variable] Failed to load configuration file.");
    return rv;
  }

  // Set up the variables
  std::string err;
  if (!m_store.configure(m_j_config, err)) {
    spdlog::critical("[vscpl2drv-variable] Invalid variable configuration: {}", err);
    releaseLogger();
    return VSCP_ERROR_PARAMETER;
  }

  vscpvar::NodeInfo info;
  memcpy(info.guid, m_guid.getGUID(), 16);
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
      spdlog::info("[vscpl2drv-variable] Restored persistent variables from {}", m_persistencePath);
    }
    else {
      spdlog::info("[vscpl2drv-variable] Persistent variables not restored ({}), defaults are used.", err);
    }
  }

  // The MDF is always available from the node (embedded MDF). It can also
  // be written to a file for tools that want it from disk or a web server.
  if (!m_mdfPath.empty()) {
    std::ofstream out(m_mdfPath, std::ios::trunc);
    if (out.is_open()) {
      out << m_store.mdf();
      spdlog::info("[vscpl2drv-variable] MDF written to {}", m_mdfPath);
    }
    else {
      spdlog::error("[vscpl2drv-variable] Unable to write MDF to {}", m_mdfPath);
    }
  }

  m_bStoreReady = true;

  // Optional websocket interface
  if (!m_wsConfig.parse(m_j_config, err)) {
    spdlog::critical("[vscpl2drv-variable] {}", err);
    m_bStoreReady = false;
    releaseLogger();
    return VSCP_ERROR_PARAMETER;
  }
  if (m_wsConfig.enable && !m_ws.start(m_wsConfig, &m_store, err)) {
    spdlog::critical("[vscpl2drv-variable] Websocket interface: {}", err);
    m_bStoreReady = false;
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  spdlog::info("[vscpl2drv-variable] {} variables, register space 0x00000000-0x{:08X}.",
               m_store.size(),
               m_store.registerEnd());

  // Start the worker thread
  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::critical("[vscpl2drv-variable] Failed to start driver.");
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  // Everything is OK
  m_bQuit = false;

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// close
//

int
CVariableDrv::close(void)
{
  // Do nothing if already terminated
  if (m_bQuit) {
    releaseLogger();
    return VSCP_ERROR_SUCCESS;
  }

  // Stop the worker thread
  stop();

  // No more writes from websocket clients
  m_ws.stop();

  // Save persistent variables
  if (m_bStoreReady) {
    savePersistent();
    m_bStoreReady = false;
  }

  releaseLogger();

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doLoadConfig
//

int
CVariableDrv::doLoadConfig(std::string &path)
{
  // Take away possible whitespace
  vscp_trim(path);

  // If first character of path is "{" we expect path to be a JSON
  // configuration string for us to parse
  if ('{' == path.at(0)) {
    spdlog::info("Configuration appears to be a JSON string.");
    try {
      m_j_config = json::parse(path);
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  // If path is a file read it
  else if (vscp_fileExists(path)) {
    spdlog::info("Configuration appears to be a file.");
    try {
      std::ifstream in(path, std::ifstream::in);
      in >> m_j_config;
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  else {
    // Configuration file does not exist
    return VSCP_ERROR_PARAMETER;
  }

  // Enable extra debug output
  if (m_j_config.contains("debug")) {
    try {
      m_bDebug = m_j_config["debug"].get<bool>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'debug' Error='{0}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'debug' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'debug' Defaults will be used.");
  }

  // Max queue size
  if (m_j_config.contains("max-queue-size")) {
    try {
      m_maxQueueSize = m_j_config["max-queue-size"].get<uint16_t>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' Error='{}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' due to unknown error.");
    }
  }

  // Variable driver settings. The variables themselves ("variables",
  // "register-base") are read by the variable store in open().
  try {
    if (m_j_config.contains("persistence-path")) {
      m_persistencePath = m_j_config["persistence-path"].get<std::string>();
    }
    if (m_j_config.contains("save-interval")) {
      m_saveInterval = m_j_config["save-interval"].get<uint32_t>();
    }
    if (m_j_config.contains("heartbeat-interval")) {
      m_heartbeatInterval = m_j_config["heartbeat-interval"].get<uint32_t>();
    }
    if (m_j_config.contains("name")) {
      m_nodeName = m_j_config["name"].get<std::string>();
      if (m_nodeName.size() > 64) {
        spdlog::warn("ReadConfig: 'name' is longer than 64 bytes and is truncated.");
        m_nodeName.resize(64);
      }
    }
    if (m_j_config.contains("mdf-url")) {
      m_mdfUrl = m_j_config["mdf-url"].get<std::string>();
      if (m_mdfUrl.size() > 32) {
        spdlog::error("ReadConfig: 'mdf-url' is longer than 32 characters and is not used.");
        m_mdfUrl.clear();
      }
    }
    if (m_j_config.contains("mdf-path")) {
      m_mdfPath = m_j_config["mdf-path"].get<std::string>();
    }
    if (m_j_config.contains("manufacturer-id")) {
      m_manufacturerId = m_j_config["manufacturer-id"].get<uint32_t>();
    }
    if (m_j_config.contains("sub-device-id")) {
      m_subDeviceId = m_j_config["sub-device-id"].get<uint32_t>();
    }
  }
  catch (const std::exception &ex) {
    spdlog::critical("ReadConfig: Invalid driver setting. Error='{}'", ex.what());
    return VSCP_ERROR_PARSING;
  }

  ///////////////////////////////////////////////////////////////////////////
  //                             Logging
  ///////////////////////////////////////////////////////////////////////////

  if (m_j_config.contains("logging") && m_j_config["logging"].is_object()) {

    json j = m_j_config["logging"];

    // Logging: file-enable-log
    if (j.contains("file-enable-log")) {
      try {
        m_bEnableFileLog = j["file-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' due to unknown error.");
      }
    }

    // Logging: file-log-level
    if (j.contains("file-log-level")) {
      std::string str;
      try {
        str = j["file-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_fileLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_fileLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_fileLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_fileLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_fileLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_fileLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_fileLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'file-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: file-pattern
    if (j.contains("file-pattern")) {
      try {
        m_fileLogPattern = j["file-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' due to unknown error.");
      }
    }

    // Logging: file-path
    if (j.contains("file-path")) {
      try {
        m_path_to_log_file = j["file-path"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-path' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-path' due to unknown error.");
      }
    }

    // Logging: file-max-size
    if (j.contains("file-max-size")) {
      try {
        m_max_log_size = j["file-max-size"].get<uint32_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' due to unknown error.");
      }
    }

    // Logging: file-max-files
    if (j.contains("file-max-files")) {
      try {
        m_max_log_files = j["file-max-files"].get<uint16_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' due to unknown error.");
      }
    }

    // Logging: console-enable-log
    if (j.contains("console-enable-log")) {
      try {
        m_bConsoleLogEnable = j["console-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' due to unknown error.");
      }
    }

    // Logging: console-log-level
    if (j.contains("console-log-level")) {
      std::string str;
      try {
        str = j["console-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_consoleLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_consoleLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_consoleLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_consoleLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_consoleLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_consoleLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_consoleLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'console-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: console-pattern
    if (j.contains("console-pattern")) {
      try {
        m_consoleLogPattern = j["console-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' due to unknown error.");
      }
    }

  } // Logging
  else {
    spdlog::info("ReadConfig: No logging has been setup.");
  }

  ///////////////////////////////////////////////////////////////////////////
  //                          Setup logger
  ///////////////////////////////////////////////////////////////////////////

  // Console log
  auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

  if (m_bConsoleLogEnable) {
    console_sink->set_level(m_consoleLogLevel);
    console_sink->set_pattern(m_consoleLogPattern);
  }
  else {
    // If disabled set to off
    console_sink->set_level(spdlog::level::off);
  }

  auto rotating_file_sink =
    std::make_shared<spdlog::sinks::rotating_file_sink_mt>(m_path_to_log_file.c_str(), m_max_log_size, m_max_log_files);

  if (m_bEnableFileLog) {
    rotating_file_sink->set_level(m_fileLogLevel);
    rotating_file_sink->set_pattern(m_fileLogPattern);
  }
  else {
    // If disabled set to off
    rotating_file_sink->set_level(spdlog::level::off);
  }

  std::vector<spdlog::sink_ptr> sinks{ console_sink, rotating_file_sink };
  auto logger = std::make_shared<spdlog::async_logger>("logger",
                                                       sinks.begin(),
                                                       sinks.end(),
                                                       spdlog::thread_pool(),
                                                       spdlog::async_overflow_policy::block);
  spdlog::drop("logger"); // From an earlier configuration of this or another instance
  spdlog::register_logger(logger);
  spdlog::set_default_logger(logger);

  spdlog::debug("Read configuration.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doSaveConfig
//

int
CVariableDrv::doSaveConfig(void)
{
  // The configuration is not changed by the driver. Variable values are
  // saved to the persistence file (savePersistent).
  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// start
//

int
CVariableDrv::start(void)
{
  spdlog::debug("[vscpl2drv-variable] Starting worker thread...");

  m_bQuit = false;

#ifdef WIN32
  m_workerThread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE) workerThread, this, 0, NULL);
  if (m_workerThread == NULL) {
    spdlog::error("[vscpl2drv-variable] Unable to start the worker thread.");
    return VSCP_ERROR_ERROR;
  }
#else
  if (pthread_create(&m_workerThread, NULL, workerThread, this)) {
    spdlog::error("[vscpl2drv-variable] Unable to start the worker thread.");
    return VSCP_ERROR_ERROR;
  }
#endif

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// stop
//

int
CVariableDrv::stop(void)
{
  // Tell the thread it's time to quit
  m_bQuit = true;

  spdlog::debug("[vscpl2drv-variable] Terminating worker thread.");

// Wait for thread to finish and clean up
#ifdef WIN32
  if (m_workerThread == NULL) { // Check if thread was created
    // Not started
    return VSCP_ERROR_SUCCESS;
  }
  WaitForSingleObject(m_workerThread, INFINITE);
  CloseHandle(m_workerThread);
  m_workerThread = NULL; // Reset thread handle
#else
  if (!m_workerThread) { // Check if thread was created
    // Not started
    return VSCP_ERROR_SUCCESS;
  }
  pthread_join(m_workerThread, NULL);
  m_workerThread = 0; // Reset thread ID
#endif

  spdlog::debug("[vscpl2drv-variable] Terminated worker thread.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// restart
//

int
CVariableDrv::restart(void)
{
  if (VSCP_ERROR_SUCCESS != stop()) {
    spdlog::warn("[vscpl2drv-variable] Failed to stop driver.");
  }

  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::warn("[vscpl2drv-variable] Failed to start driver.");
  }

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////
// addEvent2SendQueue
//
//  Add event to send queue (host --> driver --> device)
//

int
CVariableDrv::addEvent2SendQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexSendQueue);
  if (m_maxQueueSize && (m_sendQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexSendQueue);
    spdlog::warn("[vscpl2drv-variable] Send queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_sendQueue.push_back((vscpEvent *) pEvent);
#ifdef WIN32
  ReleaseSemaphore(m_semSendQueue, 1, NULL);
#else
  sem_post(&m_semSendQueue);
#endif
  pthread_mutex_unlock(&m_mutexSendQueue);
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//
//  Add event to receive queue (device --> driver --> host)
//

int
CVariableDrv::addEvent2ReceiveQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexReceiveQueue);
  if (m_maxQueueSize && (m_receiveQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexReceiveQueue);
    spdlog::warn("[vscpl2drv-variable] Receive queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_receiveQueue.push_back((vscpEvent *) pEvent);
  pthread_mutex_unlock(&m_mutexReceiveQueue);
#ifdef WIN32
  ReleaseSemaphore(m_semReceiveQueue, 1, NULL);
#else
  sem_post(&m_semReceiveQueue);
#endif
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//

int
CVariableDrv::addEvent2ReceiveQueue(vscpEventEx &ex)
{
  vscpEvent *pev = new vscpEvent();
  if (NULL == pev) {
    spdlog::error("[vscpl2drv-variable] addEvent2ReceiveQueue - Unable to allocate event storage.");
    return VSCP_ERROR_MEMORY;
  }

  pev->pdata = NULL;

  if (!vscp_convertEventExToEvent(pev, &ex)) {
    spdlog::error("[vscpl2drv-variable] Failed to convert event from ex to ev.");
    vscp_deleteEvent(pev);
    return VSCP_ERROR_ERROR;
  }

  if (vscp_doLevel2Filter(pev, &m_rxfilter)) {
    return addEvent2ReceiveQueue(pev);
  }
  else {
    vscp_deleteEvent(pev);
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
//                           Worker thread
///////////////////////////////////////////////////////////////////////////////

//
// The worker thread takes the events the host writes to the driver from the
// send queue and hands them to handleHostEvent(). Responses and heartbeats
// go to the host through the receive queue.
//

#ifdef WIN32
DWORD WINAPI
workerThread(LPVOID pData)
#else
void *
workerThread(void *pData)
#endif
{
  CVariableDrv *pDrv = (CVariableDrv *) pData;
  if (NULL == pDrv) {
    spdlog::error("[vscpl2drv-variable] workerThread: Invalid CVariableDrv pointer.");
#ifdef WIN32
    return 0;
#else
    return NULL;
#endif
  }

  spdlog::info("[vscpl2drv-variable] Worker thread started.");

  while (!pDrv->m_bQuit) {

    //--------------------------------------------------------------------
    // Wait (max 100 ms) for an event from the host to send to the device
    //--------------------------------------------------------------------

    bool bEventAvailable = false;

#ifdef WIN32
    if (WaitForSingleObject(pDrv->m_semSendQueue, 100) == WAIT_OBJECT_0) {
      bEventAvailable = true;
    }
#elif defined(__linux__)
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == -1) {
      continue;
    }
    ts.tv_nsec += 100000000; // 100 ms
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000;
    }
    if (sem_timedwait(&pDrv->m_semSendQueue, &ts) == 0) {
      bEventAvailable = true;
    }
#else
    // macOS and other Unix systems - use polling approach
    for (int i = 0; i < 10; i++) { // Poll for 100 ms total (10 * 10 ms)
      if (sem_trywait(&pDrv->m_semSendQueue) == 0) {
        bEventAvailable = true;
        break;
      }
      usleep(10000); // Sleep 10 ms
    }
#endif

    if (bEventAvailable && !pDrv->m_bQuit) {

      // Get the event from the send queue
      vscpEvent *pEvent = NULL;
      pthread_mutex_lock(&pDrv->m_mutexSendQueue);
      if (!pDrv->m_sendQueue.empty()) {
        pEvent = pDrv->m_sendQueue.front();
        pDrv->m_sendQueue.pop_front();
      }
      pthread_mutex_unlock(&pDrv->m_mutexSendQueue);

      if (NULL != pEvent) {
        pDrv->handleHostEvent(pEvent);
        vscp_deleteEvent_v2(&pEvent);
      }
    }

    // Aggregation periods, heartbeat and periodic save
    pDrv->doPeriodicWork();
  }


  spdlog::info("[vscpl2drv-variable] Worker thread terminated.");

#ifdef WIN32
  return 0;
#else
  return NULL;
#endif
}

///////////////////////////////////////////////////////////////////////////////
//                          Variable node
///////////////////////////////////////////////////////////////////////////////

static int64_t
nowUtc(void)
{
  return static_cast<int64_t>(time(NULL));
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
// sendLevel2
//

void
CVariableDrv::sendLevel2(uint16_t vscpType, const std::vector<uint8_t> &data)
{
  vscpEvent *pev = new vscpEvent;
  memset(pev, 0, sizeof(vscpEvent));

  pev->vscp_class = VSCP_CLASS2_PROTOCOL;
  pev->vscp_type  = vscpType;
  memcpy(pev->GUID, m_guid.getGUID(), 16);
  pev->timestamp = vscp_makeTimeStamp();
  vscp_setEventDateTimeBlockToNow(pev);

  size_t size   = std::min<size_t>(data.size(), VSCP_LEVEL2_MAXDATA);
  pev->sizeData = static_cast<uint16_t>(size);
  pev->pdata    = NULL;
  if (size) {
    pev->pdata = new uint8_t[size];
    memcpy(pev->pdata, data.data(), size);
  }

  if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(pev)) {
    vscp_deleteEvent_v2(&pev);
  }
}

///////////////////////////////////////////////////////////////////////////////
// sendReadWriteResponse
//
// CLASS2.PROTOCOL, Type=3: start register (4 bytes) followed by the data,
// split in frames of max 508 bytes
//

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

///////////////////////////////////////////////////////////////////////////////
// sendWhoIsThereResponse
//
// CLASS2.PROTOCOL, Type=32: GUID (16 bytes) + MDF URL (32 bytes)
//

void
CVariableDrv::sendWhoIsThereResponse(void)
{
  std::vector<uint8_t> data(m_guid.getGUID(), m_guid.getGUID() + 16);
  for (size_t i = 0; i < 32; i++) {
    data.push_back((i < m_mdfUrl.size()) ? static_cast<uint8_t>(m_mdfUrl[i]) : 0);
  }
  sendLevel2(VSCP2_TYPE_PROTOCOL_WHO_IS_THERE_RESPONSE, data);
}

///////////////////////////////////////////////////////////////////////////////
// sendEmbeddedMdf
//
// CLASS2.PROTOCOL, Type=36: index (2 bytes), total number of frames
// (2 bytes), MDF data (max 508 bytes)
//

void
CVariableDrv::sendEmbeddedMdf(void)
{
  const std::string mdf = m_store.mdf();
  const size_t chunk    = VSCP_LEVEL2_MAXDATA - 4;
  size_t frames         = (mdf.size() + chunk - 1) / chunk;

  if (frames > 0xffff) {
    spdlog::error("[vscpl2drv-variable] The MDF is too large to send embedded ({} bytes).", mdf.size());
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

///////////////////////////////////////////////////////////////////////////////
// sendHeartbeat
//
// CLASS2.INFORMATION, Type=2: node name (max 64 bytes)
//

void
CVariableDrv::sendHeartbeat(void)
{
  vscpEvent *pev = new vscpEvent;
  memset(pev, 0, sizeof(vscpEvent));

  pev->vscp_class = VSCP_CLASS2_INFORMATION;
  pev->vscp_type  = VSCP2_TYPE_INFORMATION_HEART_BEAT;
  memcpy(pev->GUID, m_guid.getGUID(), 16);
  pev->timestamp = vscp_makeTimeStamp();
  vscp_setEventDateTimeBlockToNow(pev);

  size_t size   = std::min<size_t>(m_nodeName.size(), 64);
  pev->sizeData = static_cast<uint16_t>(size);
  pev->pdata    = NULL;
  if (size) {
    pev->pdata = new uint8_t[size];
    memcpy(pev->pdata, m_nodeName.data(), size);
  }

  if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(pev)) {
    vscp_deleteEvent_v2(&pev);
  }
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
  bool bForUs = bAddressed || ((size >= 16) && (0 == memcmp(pdata, m_guid.getGUID(), 16)));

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
        std::vector<uint8_t> data(m_guid.getGUID(), m_guid.getGUID() + 16);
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
      if ((size < 22) || (0 != memcmp(pdata, m_guid.getGUID(), 16))) {
        break;
      }
      uint32_t address = readU32(pdata + 16);
      uint16_t count   = static_cast<uint16_t>((pdata[20] << 8) | pdata[21]);
      sendReadWriteResponse(address, m_store.readRegisters(address, count));
      break;
    }

    case VSCP2_TYPE_PROTOCOL_WRITE_REGISTER: {
      // GUID (16), register (4), data
      if ((size < 21) || (0 != memcmp(pdata, m_guid.getGUID(), 16))) {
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
  if (NULL == pEvent) {
    return;
  }

  // Never act on our own responses if the host sends them back
  if (0 == memcmp(pEvent->GUID, m_guid.getGUID(), 16)) {
    return;
  }

  if (m_bDebug) {
    std::string str;
    vscp_convertEventToString(str, pEvent);
    spdlog::debug("[vscpl2drv-variable] Event from host: {}", str);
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
        bool bAddressed = (0 == memcmp(pdata, m_guid.getGUID(), 16));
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
    spdlog::debug("[vscpl2drv-variable] Event updated {} variable(s).", n);
  }
}

///////////////////////////////////////////////////////////////////////////////
// doPeriodicWork
//

void
CVariableDrv::doPeriodicWork(void)
{
  int64_t now = nowUtc();

  m_store.tick(now);

  if (m_heartbeatInterval && (now - m_lastHeartbeat >= m_heartbeatInterval)) {
    m_lastHeartbeat = now;
    sendHeartbeat();
  }

  if (0 == m_lastSave) {
    m_lastSave = now;
  }
  if (m_saveInterval && (now - m_lastSave >= m_saveInterval)) {
    m_lastSave = now;
    savePersistent();
  }
}

///////////////////////////////////////////////////////////////////////////////
// savePersistent
//

bool
CVariableDrv::savePersistent(void)
{
  if (m_persistencePath.empty()) {
    return true;
  }

  std::string err;
  if (!m_store.save(m_persistencePath, err)) {
    spdlog::error("[vscpl2drv-variable] {}", err);
    return false;
  }

  spdlog::debug("[vscpl2drv-variable] Persistent variables saved to {}", m_persistencePath);
  return true;
}
