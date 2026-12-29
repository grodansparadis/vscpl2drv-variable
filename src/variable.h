// variable.h
//
// The variable driver: a Level II node whose registers are variables that
// measurement (and other) events update.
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

#ifndef VSCPL2DRV_VARIABLE_VARIABLE_H
#define VSCPL2DRV_VARIABLE_VARIABLE_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>
#include <vscp.h>

#include "report.h"
#include "varstore.h"
#include "wsserver.h"

#define VARIABLE_MAX_QUEUE 32000

/// A variable reported as a measurement event
struct reportState {
  std::string name;
  reportCfg cfg;
  double next     = 0;  ///< When the next timed report is due
  double lastSent = -1; ///< When the last report went
  bool bPending   = false; ///< On change: a change waits for min-interval
  double maxAge   = 0;     ///< Do not report a value older than this (0: always)
  std::string lastError;
};

class CVariableDrv {

public:
  CVariableDrv(void);
  ~CVariableDrv(void);

  /*!
    Read the configuration and start
    @param config Path to the JSON configuration, or the JSON itself
    @param pguid The driver's GUID (16 bytes)
    @return VSCP_ERROR_SUCCESS or an error code
  */
  int open(const std::string &config, const uint8_t *pguid);

  /// Stop, and save the persistent variables
  void close(void);

  /// An event from the host (VSCPWrite)
  void eventFromHost(const vscpEvent *pEvent);

  /// An event to the host (VSCPRead): CANAL_ERROR_SUCCESS or CANAL_ERROR_TIMEOUT
  int readEvent(vscpEvent *pEvent, unsigned long timeout);

private:
  int loadConfig(const std::string &config);
  void setupLogger(void);
  void worker(void);
  void handleHostEvent(const vscpEvent *pEvent);
  void doPeriodicWork(void);
  bool savePersistent(void);
  void onChange(const vscpvar::Variable &var, bool changed);
  void sendReport(reportState &r, double value, double now);

  void sendEvent(uint16_t vscpClass, uint16_t vscpType, const std::vector<uint8_t> &data, int priority = 3);
  void sendLevel2(uint16_t vscpType, const std::vector<uint8_t> &data);
  void sendReadWriteResponse(uint32_t address, const std::vector<uint8_t> &data);
  void handleLevel1Protocol(uint16_t vscpType, const uint8_t *pdata, size_t size, bool bAddressed);
  void handleLevel2Protocol(uint16_t vscpType, const uint8_t *pdata, size_t size);
  void sendWhoIsThereResponse(void);
  void sendEmbeddedMdf(void);
  void sendHeartbeat(void);
  void addToReceiveQueue(vscpEvent *pEvent);

  // Configuration
  nlohmann::json m_config;
  bool m_bDebug;
  size_t m_maxQueueSize;
  std::string m_persistencePath;
  double m_saveInterval;
  double m_heartbeatInterval;
  std::string m_nodeName;
  std::string m_mdfUrl;
  std::string m_mdfPath;
  uint32_t m_manufacturerId;
  uint32_t m_subDeviceId;
  uint8_t m_guid[16];

  // Logging
  bool m_bConsoleLogEnable;
  int m_consoleLogLevel;
  std::string m_consoleLogPattern;
  bool m_bFileLogEnable;
  int m_fileLogLevel;
  std::string m_fileLogPattern;
  std::string m_fileLogPath;
  size_t m_fileLogMaxSize;
  size_t m_fileLogMaxFiles;

  vscpvar::VariableStore m_store;
  vscpvar::WsConfig m_wsConfig;
  vscpvar::TcpConfig m_tcpConfig;

  /// Users that clients of the websocket and text interfaces log in as
  /// ("path-users"; none: no login)
  vscpvar::UserList m_users;
  std::string m_pathUsers;

  /// A persistent variable was created or deleted: save soon
  std::atomic<bool> m_bSaveSoon{ false };
  vscpvar::WsServer m_ws;
  std::atomic<bool> m_bWsRunning;

  // Reports (the worker and the change listener use them)
  std::mutex m_mutexReports;
  std::vector<reportState> m_reports;

  // Worker
  std::thread m_thread;
  std::mutex m_mutexHost;
  std::condition_variable m_cvHost;
  std::deque<vscpEvent *> m_hostQueue;
  bool m_bQuit;
  uint64_t m_dropped;

  double m_lastHeartbeat;
  double m_lastSave;
  bool m_bStoreReady;

  // Events to the host
  std::mutex m_mutexReceive;
  std::condition_variable m_cvReceive;
  std::deque<vscpEvent *> m_receiveQueue;
};

#endif
