// wsserver.h
//
// Optional websocket interface of the variable driver: clients list, get
// and set variables with JSON requests (see wsapi.h).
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

class WsServer {

public:
  /// A variable was updated: push it to subscribers. The driver calls this from the store's change listener.
  void onUpdate(const Variable &var, bool changed);

  WsServer() = default;
  ~WsServer();

  WsServer(const WsServer &)            = delete;
  WsServer &operator=(const WsServer &) = delete;

  /*!
    Start listening (in a thread of its own)
    @param cfg The configuration
    @param store The variables served
    @param err Set to a description on failure
    @return true if the server listens
  */
  bool start(const WsConfig &cfg, VariableStore *store, std::string &err);

  /// Stop the server and close all connections
  void stop();

  bool isRunning() const { return nullptr != m_mgr; }

private:
  /// An update waiting to be pushed to subscribers
  struct PendingUpdate {
    std::string name;
    nlohmann::json variable;
    bool changed;
  };

  static void eventHandler(struct mg_connection *c, int ev, void *ev_data);
  bool authorized(void *hm) const;
  void run();

  /// Store listener (any thread): queue the update and wake the server

  /// Server thread: push queued updates to the subscribed clients
  void deliverUpdates();

  /// Server thread: recount subscribed sessions
  void countSubscribers();

  // Subscriptions per connection id (server thread only)
  std::map<unsigned long, WsSession> m_sessions;
  std::atomic<size_t> m_subscribers{ 0 };

  std::mutex m_pendingMutex;
  std::deque<PendingUpdate> m_pending;
  uint64_t m_dropped        = 0; ///< Updates dropped since the last warning
  unsigned long m_listenerId = 0;

  WsConfig m_cfg;
  VariableStore *m_store = nullptr;
  struct mg_mgr *m_mgr   = nullptr;
  std::thread m_thread;
  std::atomic<bool> m_quit{ false };

  std::string m_certPem;
  std::string m_keyPem;
  std::string m_caPem;
};

} // namespace vscpvar

#endif
