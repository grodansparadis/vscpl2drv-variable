// wsserver.cpp
//
// Optional client interfaces of the variable driver: a websocket (JSON
// requests and text commands) and a TCP port (text commands), both served
// by one thread (see wsapi.h for the requests).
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

#include "wsserver.h"
#include "wsapi.h"

#include <chrono>
#include <cstring>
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
// TcpConfig::parse
//

bool
TcpConfig::parse(const json &config, std::string &err)
{
  if (!config.contains("tcp")) {
    return true;
  }

  const json &j = config["tcp"];
  if (!j.is_object()) {
    err = "'tcp' must be an object";
    return false;
  }

  try {
    if (j.contains("enable")) {
      enable = j["enable"].get<bool>();
    }
    if (j.contains("url")) {
      url = j["url"].get<std::string>();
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
    err = std::string("invalid 'tcp' setting: ") + e.what();
    return false;
  }

  if ((0 != url.rfind("tcp://", 0)) && (0 != url.rfind("tls://", 0))) {
    err = "tcp 'url' must start with tcp:// or tls://";
    return false;
  }
  if ((0 == url.rfind("tls://", 0)) && (certificatePath.empty() || keyPath.empty())) {
    err = "a tls:// text interface needs tls 'certificate' and 'key'";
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

static bool
readTls(const std::string &cert,
        const std::string &key,
        const std::string &ca,
        std::string &certPem,
        std::string &keyPem,
        std::string &caPem,
        std::string &err)
{
  if (!readFile(cert, certPem)) {
    err = "unable to read the TLS certificate '" + cert + "'";
    return false;
  }
  if (!readFile(key, keyPem)) {
    err = "unable to read the TLS key '" + key + "'";
    return false;
  }
  caPem.clear();
  if (!ca.empty() && !readFile(ca, caPem)) {
    err = "unable to read the TLS CA '" + ca + "'";
    return false;
  }
  return true;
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

static bool
isLocalUrl(const std::string &url)
{
  size_t p = url.find("://");
  std::string host = (std::string::npos == p) ? url : url.substr(p + 3);
  return (0 == host.rfind("127.", 0)) || (0 == host.rfind("localhost", 0)) || (0 == host.rfind("[::1]", 0));
}

bool
WsServer::start(const WsConfig &ws, const TcpConfig &tcp, const UserList *users, VariableStore *store,
                std::string &err)
{
  stop();

  m_cfg    = ws;
  m_tcpCfg = tcp;
  m_users  = users;
  m_store  = store;

  if (!m_cfg.enable && !m_tcpCfg.enable) {
    err = "neither the websocket nor the tcp interface is enabled";
    return false;
  }

  std::string url = listenUrl(m_cfg.url);
  if (m_cfg.enable && mg_url_is_ssl(url.c_str()) &&
      !readTls(m_cfg.certificatePath, m_cfg.keyPath, m_cfg.caPath, m_certPem, m_keyPem, m_caPem, err)) {
    return false;
  }
  if (m_tcpCfg.enable && mg_url_is_ssl(m_tcpCfg.url.c_str()) &&
      !readTls(m_tcpCfg.certificatePath, m_tcpCfg.keyPath, m_tcpCfg.caPath, m_tcpCertPem, m_tcpKeyPem, m_tcpCaPem,
               err)) {
    return false;
  }

  mg_log_set(MG_LL_ERROR);

  m_mgr = new mg_mgr;
  mg_mgr_init(m_mgr);

  auto fail = [this, &err](const std::string &msg) {
    mg_mgr_free(m_mgr);
    delete m_mgr;
    m_mgr = nullptr;
    err   = msg;
    return false;
  };

  // Lets the store listener wake the server when there are updates to push
  if (!mg_wakeup_init(m_mgr)) {
    return fail("unable to set up the server wakeup");
  }

  m_wakeupId = 0;
  if (m_cfg.enable) {
    struct mg_connection *listener = mg_http_listen(m_mgr, url.c_str(), wsEventHandler, this);
    if (nullptr == listener) {
      return fail("unable to listen on " + m_cfg.url);
    }
    m_wakeupId = listener->id;
  }
  if (m_tcpCfg.enable) {
    struct mg_connection *listener = mg_listen(m_mgr, m_tcpCfg.url.c_str(), tcpEventHandler, this);
    if (nullptr == listener) {
      return fail("unable to listen on " + m_tcpCfg.url);
    }
    if (0 == m_wakeupId) {
      m_wakeupId = listener->id;
    }
  }

  m_clients.clear();
  m_subscribers = 0;
  m_pending.clear();

  bool haveUsers = (nullptr != m_users) && !m_users->empty();
  if (!haveUsers) {
    if (m_cfg.enable && m_cfg.token.empty() && !isLocalUrl(url)) {
      spdlog::warn("The websocket interface on {} has no token and no users: anyone who can reach it "
                   "can read all variables and write the \"rw\" ones.",
                   m_cfg.url);
    }
    if (m_tcpCfg.enable && !isLocalUrl(m_tcpCfg.url)) {
      spdlog::warn("The text interface on {} has no users: anyone who can reach it "
                   "can read all variables and write the \"rw\" ones.",
                   m_tcpCfg.url);
    }
  }

  // From here only the server thread uses the manager
  m_quit   = false;
  m_thread = std::thread(&WsServer::run, this);

  if (m_cfg.enable) {
    spdlog::info("Websocket interface listening on {}{}", m_cfg.url, m_cfg.path);
  }
  if (m_tcpCfg.enable) {
    spdlog::info("Text interface listening on {}", m_tcpCfg.url);
  }
  if (haveUsers) {
    spdlog::info("Clients log in as one of {} users.", m_users->size());
  }
  return true;
}

void
WsServer::stop()
{
  if (nullptr == m_mgr) {
    return;
  }

  // The driver no longer passes updates on (it calls onUpdate only while the server runs)
  m_quit = true;
  if (m_thread.joinable()) {
    m_thread.join();
  }

  m_clients.clear();
  m_subscribers = 0;
  m_pending.clear();

  mg_mgr_free(m_mgr);
  delete m_mgr;
  m_mgr = nullptr;

  spdlog::info("Websocket/text interface stopped.");
}

static double
steadySeconds()
{
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void
WsServer::run()
{
  while (!m_quit) {
    mg_mgr_poll(m_mgr, 100);
    deliverUpdates();
    deliverTimers();
  }
}

// Max number of updates waiting to be pushed; the oldest are dropped
static const size_t MAX_PENDING_UPDATES = 10000;

// A client that has this much unsent data gets no more updates until it
// has caught up
static const size_t MAX_CLIENT_BACKLOG = 4 * 1024 * 1024;

// Longest line of the text interface
static const size_t MAX_LINE = 8192;

// A copy of a variable for the queue, without what a push does not need
static Variable
pushCopy(const Variable &var)
{
  Variable v = var;
  v.sources.clear();
  v.dependents.clear();
  return v;
}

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
    m_pending.push_back({ "update", pushCopy(var), changed });
  }

  // Thread safe; wakes mg_mgr_poll() so the update goes out right away
  mg_wakeup(m_mgr, m_wakeupId, "u", 1);
}

void
WsServer::onStructure(const Variable &var, bool created)
{
  {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pending.push_back({ created ? "created" : "deleted", pushCopy(var), true });
  }
  mg_wakeup(m_mgr, m_wakeupId, "s", 1);
}

ApiContext
WsServer::context(const Client &client) const
{
  ApiContext ctx;
  ctx.store     = m_store;
  ctx.users     = m_users;
  ctx.now       = static_cast<int64_t>(time(nullptr));
  ctx.steadyNow = steadySeconds();
  ctx.ip        = client.ip;
  ctx.ip6       = client.ip6;
  return ctx;
}

void
WsServer::send(struct mg_connection *c, const Client &client, const std::string &msg)
{
  if (msg.empty()) {
    return;
  }
  if (client.tcp) {
    mg_send(c, msg.data(), msg.size());
    return;
  }
  // A websocket message is one frame: no line end after the last line
  size_t len = msg.size();
  while ((len > 0) && (('\n' == msg[len - 1]) || ('\r' == msg[len - 1]))) {
    len--;
  }
  mg_ws_send(c, msg.data(), len, WEBSOCKET_OP_TEXT);
}

static std::string
addressText(const uint8_t *ip, bool ip6)
{
  struct mg_addr a;
  memset(&a, 0, sizeof(a));
  memcpy(a.addr.ip, ip, 16);
  a.is_ip6 = ip6;
  char buf[64];
  mg_snprintf(buf, sizeof(buf), "%M", mg_print_ip, &a);
  return buf;
}

void
WsServer::handleMessage(struct mg_connection *c, Client &client, const std::string &request)
{
  ApiContext ctx       = context(client);
  int failedBefore     = client.session.failedLogins;
  std::string response = handleRequest(ctx, client.session, request);
  if (client.session.failedLogins > failedBefore) {
    spdlog::warn("{} interface: failed login from {}.", client.tcp ? "Text" : "Websocket",
                 addressText(client.ip, client.ip6));
  }
  countSubscribers();
  send(c, client, response);
  if (client.session.closeRequested) {
    c->is_draining = 1;
  }
}

void
WsServer::handleTcpData(struct mg_connection *c, Client &client)
{
  client.lineBuffer.append(reinterpret_cast<const char *>(c->recv.buf), c->recv.len);
  mg_iobuf_del(&c->recv, 0, c->recv.len);

  size_t pos;
  while (!client.session.closeRequested && (std::string::npos != (pos = client.lineBuffer.find('\n')))) {
    std::string line = client.lineBuffer.substr(0, pos);
    client.lineBuffer.erase(0, pos + 1);
    handleMessage(c, client, line);
  }

  if (client.lineBuffer.size() > MAX_LINE) {
    send(c, client, "-OK - The line is too long.\r\n");
    c->is_draining = 1;
  }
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
    spdlog::warn("Websocket/text: {} variable updates were dropped (too many waiting).", dropped);
  }

  for (const auto &upd : pending) {
    // The message is made once for each format
    std::string msgJson;
    std::string msgText;
    for (struct mg_connection *c = m_mgr->conns; nullptr != c; c = c->next) {
      if (c->is_closing || c->is_listening) {
        continue;
      }
      auto it = m_clients.find(c->id);
      if (it == m_clients.end()) {
        continue;
      }
      Client &client = it->second;
      if (!client.tcp && !c->is_websocket) {
        continue;
      }

      bool wanted = false;
      if ("update" == upd.event) {
        wanted = client.session.wants(upd.variable.name, upd.changed);
      }
      else if ("created" == upd.event) {
        wanted = client.session.all;
      }
      else { // deleted
        wanted = client.session.all || client.session.names.count(upd.variable.name) ||
                 client.session.timers.count(upd.variable.name);
        client.session.forget(upd.variable.name);
      }
      if (!wanted || (c->send.len > MAX_CLIENT_BACKLOG)) {
        continue; // A slow client misses updates rather than using all memory
      }

      std::string &msg = client.session.textPush ? msgText : msgJson;
      if (msg.empty()) {
        msg = pushMessage(upd.event, upd.variable, upd.changed, client.session.textPush);
      }
      send(c, client, msg);
    }
  }
}

void
WsServer::deliverTimers()
{
  double now = steadySeconds();

  for (struct mg_connection *c = m_mgr->conns; nullptr != c; c = c->next) {
    if (c->is_closing || c->is_listening) {
      continue;
    }
    auto it = m_clients.find(c->id);
    if ((it == m_clients.end()) || it->second.session.timers.empty()) {
      continue;
    }
    Client &client = it->second;

    for (auto &item : client.session.timers) {
      TimerReport &t = item.second;
      if (now < t.next) {
        continue;
      }
      // Skip reports that were missed rather than sending a burst
      t.next += static_cast<double>(t.interval);
      if (t.next <= now) {
        t.next = now + static_cast<double>(t.interval);
      }
      if (c->send.len > MAX_CLIENT_BACKLOG) {
        continue;
      }
      std::vector<std::string> names;
      if ("*" == item.first) {
        names = m_store->names();
      }
      else {
        names.push_back(item.first);
      }
      for (const auto &name : names) {
        auto var = m_store->get(name);
        if (var) {
          send(c, client, pushMessage("timer", *var, false, client.session.textPush));
        }
      }
    }
  }
}

void
WsServer::countSubscribers()
{
  size_t n = 0;
  for (const auto &item : m_clients) {
    if (item.second.session.subscribed()) {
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
WsServer::tokenOk(void *ev_data) const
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

bool
WsServer::tlsSetup(struct mg_connection *c, bool tcp)
{
  if (!c->is_tls) {
    return true;
  }
  const std::string &cert = tcp ? m_tcpCertPem : m_certPem;
  const std::string &key  = tcp ? m_tcpKeyPem : m_keyPem;
  const std::string &ca   = tcp ? m_tcpCaPem : m_caPem;
  struct mg_tls_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.cert = mg_str_n(cert.data(), cert.size());
  opts.key  = mg_str_n(key.data(), key.size());
  if (!ca.empty()) {
    opts.ca = mg_str_n(ca.data(), ca.size());
  }
  mg_tls_init(c, &opts);
  return true;
}

static void
clientAddress(struct mg_connection *c, uint8_t *ip, bool &ip6)
{
  memcpy(ip, c->rem.addr.ip, 16);
  ip6 = c->rem.is_ip6;
}

void
WsServer::wsEventHandler(struct mg_connection *c, int ev, void *ev_data)
{
  WsServer *self = static_cast<WsServer *>(c->fn_data);
  if (nullptr == self) {
    return;
  }

  switch (ev) {

    case MG_EV_ACCEPT:
      self->tlsSetup(c, false);
      break;

    case MG_EV_HTTP_MSG: {
      struct mg_http_message *hm = static_cast<struct mg_http_message *>(ev_data);
      if (0 != mg_strcmp(hm->uri, mg_str(self->m_cfg.path.c_str()))) {
        mg_http_reply(c, 404, "", "Not found\n");
        break;
      }
      if (!self->tokenOk(ev_data)) {
        spdlog::warn("Websocket client refused: wrong or missing token.");
        mg_http_reply(c, 401, "", "Unauthorized\n");
        break;
      }

      Client client;
      client.tcp = false;
      clientAddress(c, client.ip, client.ip6);

      // Scripts can log in with HTTP basic auth when they connect
      struct mg_str *auth = mg_http_get_header(hm, "Authorization");
      if ((nullptr != auth) && (auth->len > 6) && (0 == strncmp(auth->buf, "Basic ", 6))) {
        char user[256] = { 0 };
        char pass[256] = { 0 };
        mg_http_creds(hm, user, sizeof(user), pass, sizeof(pass));
        std::string err;
        ApiContext ctx = self->context(client);
        if (!loginClient(ctx, client.session, user, pass, err)) {
          spdlog::warn("Websocket client refused: {} (from {}).", err, addressText(client.ip, client.ip6));
          mg_http_reply(c, 401, "WWW-Authenticate: Basic realm=\"vscpl2drv-variable\"\r\n", "Unauthorized\n");
          break;
        }
      }

      self->m_clients[c->id] = client;
      mg_ws_upgrade(c, hm, NULL);
      break;
    }

    case MG_EV_WS_MSG: {
      struct mg_ws_message *wm = static_cast<struct mg_ws_message *>(ev_data);
      auto it                  = self->m_clients.find(c->id);
      if (it == self->m_clients.end()) {
        break;
      }
      self->handleMessage(c, it->second, std::string(wm->data.buf, wm->data.len));
      break;
    }

    case MG_EV_CLOSE:
      if (self->m_clients.erase(c->id)) {
        self->countSubscribers();
      }
      break;

    default:
      break;
  }
}

void
WsServer::tcpEventHandler(struct mg_connection *c, int ev, void *ev_data)
{
  (void) ev_data;
  WsServer *self = static_cast<WsServer *>(c->fn_data);
  if ((nullptr == self) || c->is_listening) {
    return;
  }

  switch (ev) {

    case MG_EV_ACCEPT: {
      self->tlsSetup(c, true);
      Client client;
      client.tcp = true;
      clientAddress(c, client.ip, client.ip6);
      self->m_clients[c->id] = client;
      bool haveUsers         = (nullptr != self->m_users) && !self->m_users->empty();
      std::string hello      = "+OK - VSCP variable driver text interface. ";
      hello += haveUsers ? "Log in with USER and PASS. HELP lists the commands.\r\n"
                         : "HELP lists the commands.\r\n";
      mg_send(c, hello.data(), hello.size());
      break;
    }

    case MG_EV_READ: {
      auto it = self->m_clients.find(c->id);
      if (it != self->m_clients.end()) {
        self->handleTcpData(c, it->second);
      }
      break;
    }

    case MG_EV_CLOSE:
      if (self->m_clients.erase(c->id)) {
        self->countSubscribers();
      }
      break;

    default:
      break;
  }
}

} // namespace vscpvar
