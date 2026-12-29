// wsserver.h
//
// Optional client interfaces of the variable driver: a websocket (JSON
// requests and text commands) and a TCP port (text commands), both served
// by one thread (see wsapi.h for the requests).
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

#ifndef VSCPL2DRV_VARIABLE_WSSERVER_H
#define VSCPL2DRV_VARIABLE_WSSERVER_H

#include "users.h"
#include "varstore.h"
#include "wsapi.h"

#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

struct mg_mgr;
struct mg_connection;

namespace vscpvar {

/// The "websocket" block of the configuration
struct WsConfig {
  bool enable      = false;
  std::string url  = "ws://127.0.0.1:8885"; ///< ws:// or wss:// listen URL
  std::string path = "/variables";          ///< Path clients connect to
  std::string token;                        ///< Required from clients if set
  std::string certificatePath;              ///< wss: PEM certificate
  std::string keyPath;                      ///< wss: PEM private key
  std::string caPath;                       ///< wss: CA, clients need a certificate signed by it

  /*!
    Read the "websocket" block of the configuration (if there is one)
    @return false with err set if the block is invalid
  */
  bool parse(const nlohmann::json &config, std::string &err);
};

/// The "tcp" block of the configuration: the text interface
struct TcpConfig {
  bool enable     = false;
  std::string url = "tcp://127.0.0.1:8886"; ///< tcp:// or tls:// listen URL
  std::string certificatePath;              ///< tls: PEM certificate
  std::string keyPath;                      ///< tls: PEM private key
  std::string caPath;                       ///< tls: CA, clients need a certificate signed by it

  /*!
    Read the "tcp" block of the configuration (if there is one)
    @return false with err set if the block is invalid
  */
  bool parse(const nlohmann::json &config, std::string &err);
};

class WsServer {

public:
  WsServer() = default;
  ~WsServer();

  WsServer(const WsServer &)            = delete;
  WsServer &operator=(const WsServer &) = delete;

  /// A variable was updated: push it to subscribers. The driver calls this
  /// from the store's change listener.
  void onUpdate(const Variable &var, bool changed);

  /// A variable was created or deleted: tell the clients. The driver calls
  /// this from the store's structure listener.
  void onStructure(const Variable &var, bool created);

  /*!
    Start listening (in a thread of its own)
    @param ws The websocket configuration (not started unless enabled)
    @param tcp The text interface configuration (not started unless enabled)
    @param users The users clients log in as (nullptr or empty: no login).
      Must stay valid until stop().
    @param store The variables served
    @param err Set to a description on failure
    @return true if the server listens
  */
  bool start(const WsConfig &ws, const TcpConfig &tcp, const UserList *users, VariableStore *store,
             std::string &err);

  /// The websocket only, without users (as the first version)
  bool start(const WsConfig &ws, VariableStore *store, std::string &err)
  {
    return start(ws, TcpConfig(), nullptr, store, err);
  }

  /// Stop the server and close all connections
  void stop();

  bool isRunning() const { return nullptr != m_mgr; }

private:
  /// A message waiting to be pushed: "update", "created" or "deleted"
  struct PendingUpdate {
    std::string event;
    Variable variable;
    bool changed;
  };

  /// One connected client
  struct Client {
    ClientSession session;
    bool tcp = false;        ///< Text interface (else websocket)
    std::string lineBuffer;  ///< Text interface: received, not yet a whole line
    uint8_t ip[16] = { 0 };
    bool ip6 = false;
  };

  static void wsEventHandler(struct mg_connection *c, int ev, void *ev_data);
  static void tcpEventHandler(struct mg_connection *c, int ev, void *ev_data);
  bool tokenOk(void *hm) const;
  bool tlsSetup(struct mg_connection *c, bool tcp);
  void run();

  ApiContext context(const Client &client) const;
  void send(struct mg_connection *c, const Client &client, const std::string &msg);
  void handleMessage(struct mg_connection *c, Client &client, const std::string &request);
  void handleTcpData(struct mg_connection *c, Client &client);

  /// Server thread: push queued messages to the clients
  void deliverUpdates();
  /// Server thread: send the timer reports that are due
  void deliverTimers();
  /// Server thread: recount subscribed clients
  void countSubscribers();

  // The clients by connection id (server thread only)
  std::map<unsigned long, Client> m_clients;
  std::atomic<size_t> m_subscribers{ 0 };

  std::mutex m_pendingMutex;
  std::deque<PendingUpdate> m_pending;
  uint64_t m_dropped = 0; ///< Updates dropped since the last warning

  unsigned long m_wakeupId = 0; ///< A listener that wakes the server
  WsConfig m_cfg;
  TcpConfig m_tcpCfg;
  const UserList *m_users = nullptr;
  VariableStore *m_store  = nullptr;
  struct mg_mgr *m_mgr    = nullptr;
  std::thread m_thread;
  std::atomic<bool> m_quit{ false };
  std::string m_certPem;
  std::string m_keyPem;
  std::string m_caPem;
  std::string m_tcpCertPem;
  std::string m_tcpKeyPem;
  std::string m_tcpCaPem;
};

} // namespace vscpvar

#endif
