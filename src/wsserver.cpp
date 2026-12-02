// wsserver.cpp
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

#include "wsserver.h"
#include "wsapi.h"

#include <ctime>
#include <fstream>
#include <sstream>

#include "mongoose.h"
#include "spdlog/spdlog.h"

using json = nlohmann::json;

namespace vscpvar {

///////////////////////////////////////////////////////////////////////////////
// WsConfig::parse
//

bool
WsConfig::parse(const json &config, std::string &err)
{
  if (!config.contains("websocket")) {
    return true;
  }

  const json &j = config["websocket"];
  if (!j.is_object()) {
    err = "'websocket' must be an object";
    return false;
  }

  try {
    if (j.contains("enable")) {
      enable = j["enable"].get<bool>();
    }
    if (j.contains("url")) {
      url = j["url"].get<std::string>();
    }
    if (j.contains("path")) {
      path = j["path"].get<std::string>();
    }
    if (j.contains("token")) {
      token = j["token"].get<std::string>();
    }
    if (j.contains("tls")) {
      const json &t = j["tls"];
      if (t.contains("certificate")) {
        certificatePath = t["certificate"].get<std::string>();
      }
      if (t.contains("key")) {
        keyPath = t["key"].get<std::string>();
      }
      if (t.contains("ca")) {
        caPath = t["ca"].get<std::string>();
      }
    }
  }
  catch (const std::exception &e) {
    err = std::string("invalid 'websocket' setting: ") + e.what();
    return false;
  }

  if ((0 != url.rfind("ws://", 0)) && (0 != url.rfind("wss://", 0))) {
    err = "websocket 'url' must start with ws:// or wss://";
    return false;
  }
  if (path.empty() || ('/' != path[0])) {
    err = "websocket 'path' must start with '/'";
    return false;
  }
  if (token.size() > 255) {
    err = "websocket 'token' can be at most 255 characters";
    return false;
  }
  if ((0 == url.rfind("wss://", 0)) && (certificatePath.empty() || keyPath.empty())) {
    err = "a wss:// websocket needs tls 'certificate' and 'key'";
    return false;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// WsServer
//

WsServer::~WsServer()
{
  stop();
}

static bool
readFile(const std::string &path, std::string &content)
{
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  std::stringstream ss;
  ss << in.rdbuf();
  content = ss.str();
  return !in.bad() && !content.empty();
}

// Mongoose wants ws/wss URLs as http/https listeners
static std::string
listenUrl(const std::string &url)
{
  if (0 == url.rfind("wss://", 0)) {
    return "https://" + url.substr(6);
  }
  if (0 == url.rfind("ws://", 0)) {
    return "http://" + url.substr(5);
  }
  return url;
}

bool
WsServer::start(const WsConfig &cfg, VariableStore *store, std::string &err)
{
  stop();

  m_cfg   = cfg;
  m_store = store;

  std::string url = listenUrl(m_cfg.url);

  if (mg_url_is_ssl(url.c_str())) {
    if (!readFile(m_cfg.certificatePath, m_certPem)) {
      err = "unable to read the TLS certificate '" + m_cfg.certificatePath + "'";
      return false;
    }
    if (!readFile(m_cfg.keyPath, m_keyPem)) {
      err = "unable to read the TLS key '" + m_cfg.keyPath + "'";
      return false;
    }
    m_caPem.clear();
    if (!m_cfg.caPath.empty() && !readFile(m_cfg.caPath, m_caPem)) {
      err = "unable to read the TLS CA '" + m_cfg.caPath + "'";
      return false;
    }
  }

  mg_log_set(MG_LL_ERROR);

  m_mgr = new mg_mgr;
  mg_mgr_init(m_mgr);

  // Lets the store listener wake the server when there are updates to push
  if (!mg_wakeup_init(m_mgr)) {
    mg_mgr_free(m_mgr);
    delete m_mgr;
    m_mgr = nullptr;
    err   = "unable to set up the websocket wakeup";
    return false;
  }

  struct mg_connection *listener = mg_http_listen(m_mgr, url.c_str(), eventHandler, this);
  if (nullptr == listener) {
    mg_mgr_free(m_mgr);
    delete m_mgr;
    m_mgr = nullptr;
    err   = "unable to listen on " + m_cfg.url;
    return false;
  }
  m_listenerId = listener->id;

  m_sessions.clear();
  m_subscribers = 0;
  m_pending.clear();
  m_store->setChangeListener([this](const Variable &var, bool changed) { onUpdate(var, changed); });

  if (m_cfg.token.empty()) {
    std::string host = url.substr(url.find("://") + 3);
    if ((0 != host.rfind("127.", 0)) && (0 != host.rfind("localhost", 0)) && (0 != host.rfind("[::1]", 0))) {
      spdlog::warn("[vscpl2drv-variable] The websocket interface on {} has no token: anyone who can reach it "
                   "can read all variables and write the \"rw\" ones.",
                   m_cfg.url);
    }
  }

  // From here only the server thread uses the manager
  m_quit   = false;
  m_thread = std::thread(&WsServer::run, this);

  spdlog::info("[vscpl2drv-variable] Websocket interface listening on {}{}", m_cfg.url, m_cfg.path);
  return true;
}

void
WsServer::stop()
{
  if (nullptr == m_mgr) {
    return;
  }

  // No more updates from the store
  m_store->setChangeListener(nullptr);

  m_quit = true;
  if (m_thread.joinable()) {
    m_thread.join();
  }

  m_sessions.clear();
  m_subscribers = 0;
  m_pending.clear();

  mg_mgr_free(m_mgr);
  delete m_mgr;
  m_mgr = nullptr;

  spdlog::info("[vscpl2drv-variable] Websocket interface stopped.");
}

void
WsServer::run()
{
  while (!m_quit) {
    mg_mgr_poll(m_mgr, 100);
    deliverUpdates();
  }
}

// Max number of updates waiting to be pushed; the oldest are dropped
static const size_t MAX_PENDING_UPDATES = 10000;

// A client that has this much unsent data gets no more updates until it
// has caught up
static const size_t MAX_CLIENT_BACKLOG = 4 * 1024 * 1024;

void
WsServer::onUpdate(const Variable &var, bool changed)
{
  if (0 == m_subscribers) {
    return;
  }

  {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    if (m_pending.size() >= MAX_PENDING_UPDATES) {
      m_pending.pop_front();
      m_dropped++;
    }
    m_pending.push_back({ var.name, variableToJson(var), changed });
  }

  // Thread safe; wakes mg_mgr_poll() so the update goes out right away
  mg_wakeup(m_mgr, m_listenerId, "u", 1);
}

void
WsServer::deliverUpdates()
{
  std::deque<PendingUpdate> pending;
  uint64_t dropped = 0;
  {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    pending.swap(m_pending);
    dropped   = m_dropped;
    m_dropped = 0;
  }

  if (dropped) {
    spdlog::warn("[vscpl2drv-variable] Websocket: {} variable updates were dropped (too many waiting).", dropped);
  }

  for (const auto &upd : pending) {
    std::string msg;
    for (struct mg_connection *c = m_mgr->conns; nullptr != c; c = c->next) {
      if (!c->is_websocket || c->is_closing) {
        continue;
      }
      auto it = m_sessions.find(c->id);
      if ((it == m_sessions.end()) || !it->second.wants(upd.name, upd.changed)) {
        continue;
      }
      if (c->send.len > MAX_CLIENT_BACKLOG) {
        continue; // A slow client misses updates rather than using all memory
      }
      if (msg.empty()) {
        msg = updateNotification(upd.variable, upd.changed);
      }
      mg_ws_send(c, msg.data(), msg.size(), WEBSOCKET_OP_TEXT);
    }
  }
}

void
WsServer::countSubscribers()
{
  size_t n = 0;
  for (const auto &item : m_sessions) {
    if (item.second.subscribed()) {
      n++;
    }
  }
  m_subscribers = n;
}

// Compare without leaking the position of the first difference
static bool
equalConstantTime(const std::string &a, const std::string &b)
{
  unsigned char diff = (a.size() == b.size()) ? 0 : 1;
  for (size_t i = 0; i < a.size(); i++) {
    diff |= static_cast<unsigned char>(a[i] ^ ((i < b.size()) ? b[i] : 0));
  }
  return 0 == diff;
}

// The token is taken from "Authorization: Bearer <token>" or, for clients
// that can not set headers (web browsers), from "?token=<token>"
bool
WsServer::authorized(void *ev_data) const
{
  if (m_cfg.token.empty()) {
    return true;
  }

  struct mg_http_message *hm = static_cast<struct mg_http_message *>(ev_data);

  struct mg_str *auth = mg_http_get_header(hm, "Authorization");
  if (nullptr != auth) {
    std::string value(auth->buf, auth->len);
    const std::string bearer = "Bearer ";
    if ((value.size() > bearer.size()) && (0 == value.compare(0, bearer.size(), bearer))) {
      return equalConstantTime(value.substr(bearer.size()), m_cfg.token);
    }
  }

  char buf[256];
  int n = mg_http_get_var(&hm->query, "token", buf, sizeof(buf));
  if (n > 0) {
    return equalConstantTime(std::string(buf, static_cast<size_t>(n)), m_cfg.token);
  }

  return false;
}

void
WsServer::eventHandler(struct mg_connection *c, int ev, void *ev_data)
{
  WsServer *self = static_cast<WsServer *>(c->fn_data);
  if (nullptr == self) {
    return;
  }

  switch (ev) {

    case MG_EV_ACCEPT:
      if (c->is_tls) {
        struct mg_tls_opts opts;
        memset(&opts, 0, sizeof(opts));
        opts.cert = mg_str_n(self->m_certPem.data(), self->m_certPem.size());
        opts.key  = mg_str_n(self->m_keyPem.data(), self->m_keyPem.size());
        if (!self->m_caPem.empty()) {
          opts.ca = mg_str_n(self->m_caPem.data(), self->m_caPem.size());
        }
        mg_tls_init(c, &opts);
      }
      break;

    case MG_EV_HTTP_MSG: {
      struct mg_http_message *hm = static_cast<struct mg_http_message *>(ev_data);
      if (0 != mg_strcmp(hm->uri, mg_str(self->m_cfg.path.c_str()))) {
        mg_http_reply(c, 404, "", "Not found\n");
        break;
      }
      if (!self->authorized(ev_data)) {
        spdlog::warn("[vscpl2drv-variable] Websocket client refused: wrong or missing token.");
        mg_http_reply(c, 401, "", "Unauthorized\n");
        break;
      }
      mg_ws_upgrade(c, hm, NULL);
      break;
    }

    case MG_EV_WS_MSG: {
      struct mg_ws_message *wm = static_cast<struct mg_ws_message *>(ev_data);
      std::string request(wm->data.buf, wm->data.len);
      WsSession &session = self->m_sessions[c->id];
      std::string response =
        handleWsRequest(*self->m_store, session, request, static_cast<int64_t>(time(nullptr)));
      self->countSubscribers();
      mg_ws_send(c, response.data(), response.size(), WEBSOCKET_OP_TEXT);
      break;
    }

    case MG_EV_CLOSE:
      if (self->m_sessions.erase(c->id)) {
        self->countSubscribers();
      }
      break;

    default:
      break;
  }
}

} // namespace vscpvar
