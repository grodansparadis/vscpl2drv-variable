// wsapi.h
//
// The requests of the websocket and text interfaces: JSON requests (one
// JSON object a message) and text commands (one command a line, as the
// VSCP tcp/ip interface), the login of clients and what they subscribe to.
// Kept apart from the server (wsserver.h) so it can be tested without
// sockets.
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

#ifndef VSCPL2DRV_VARIABLE_WSAPI_H
#define VSCPL2DRV_VARIABLE_WSAPI_H

#include "users.h"
#include "varstore.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

namespace vscpvar {

/// UTC seconds as ISO 8601, "2026-12-29T10:15:39Z" ("" for 0)
std::string
isoTime(int64_t utcSeconds);

/// A variable as the websocket interface describes it
nlohmann::json
variableToJson(const Variable &var);

/// A variable value as the text interface writes it: strings quoted (with
/// \" \\ \r \n \t escapes), everything else as is
std::string
textValue(const Variable &var);

/// A timer report of one variable ("*": all variables)
struct TimerReport {
  int64_t interval = 0; ///< Seconds
  double next      = 0; ///< When the next report is due (steady clock seconds)
};

/// One client of the websocket or text interface: its login and what it
/// has subscribed to
struct ClientSession {
  // Login
  Access access = Access::None; ///< What the client may do (when there are users)
  std::string user;             ///< The logged in user
  std::string pendingUser;      ///< Text interface: USER given, PASS expected
  int failedLogins    = 0;
  bool closeRequested = false; ///< QUIT, or too many failed logins

  // Updates pushed when a variable is updated
  bool all         = false; ///< All variables
  std::set<std::string> names;
  bool everyUpdate = false; ///< Also updates that give the same value

  /// Reports at an interval, by variable name ("*" for all)
  std::map<std::string, TimerReport> timers;

  /// Pushed messages as text lines (AUTO ...) rather than JSON. Set by the
  /// last subscription request: AUTO (text) or subscribe/timer (JSON).
  bool textPush = false;

  bool subscribed() const { return all || !names.empty(); }

  /// Should an update of this variable be pushed to the client?
  bool wants(const std::string &name, bool changed) const
  {
    return (changed || everyUpdate) && (all || names.count(name));
  }

  /// Forget a deleted variable
  void forget(const std::string &name)
  {
    names.erase(name);
    timers.erase(name);
  }
};

/// Older name, kept for code written for the first websocket interface
using WsSession = ClientSession;

/// What a request is handled with
struct ApiContext {
  VariableStore *store   = nullptr;
  /*!
    The users clients log in as. nullptr or empty: no login, and every
    client may read and write the "rw" variables but not create or delete.
  */
  const UserList *users  = nullptr;
  int64_t now            = 0;     ///< UTC seconds
  double steadyNow       = 0;     ///< Steady clock seconds (timer reports)
  const uint8_t *ip      = nullptr; ///< Address of the client (remotes of the users)
  bool ip6               = false;
};

/// What the client may do now
Access
clientAccess(const ApiContext &ctx, const ClientSession &session);

/*!
  Log in a client (JSON "login", text USER/PASS, HTTP basic auth).
  @return true on success; else err says why. After 3 failed logins the
    session asks to be closed.
*/
bool
loginClient(const ApiContext &ctx, ClientSession &session, const std::string &user, const std::string &password,
            std::string &err);

/*!
  The message pushed to subscribed clients when a variable is updated:
    { "event": "update", "changed": true, "variable": { ... } }
  @param variable The variable as variableToJson() describes it
  @param changed false if the update gave the same value as before
*/
std::string
updateNotification(const nlohmann::json &variable, bool changed);

/*!
  A message pushed to a client: why ("update", "timer", "created" or
  "deleted"), as JSON or as a text line:
    { "event": "timer", "variable": { ... } }   AUTO name,TIMER,value,time
    { "event": "update", ... }                  AUTO name,CHANGE,value,time
    { "event": "created", "variable": { ... } } CREATED name
    { "event": "deleted", "name": "x" }         DELETED name
*/
std::string
pushMessage(const std::string &event, const Variable &var, bool changed, bool text);

/*!
  Handle one request: a JSON object (the message starts with '{') or a
  text command. JSON gets a JSON response, a text command text lines
  ending with "+OK - ..." or "-OK - ...".

  JSON requests ("id" is optional and is echoed in the response):
    { "cmd": "login", "user": "admin", "password": "secret" }
    { "cmd": "list" }
    { "cmd": "get", "name": "temp" }
    { "cmd": "set", "name": "setpoint", "value": 22 }
    { "cmd": "create", "name": "x", "type": "string", "size": 32, "persistent": true, "value": "hi" }
    { "cmd": "delete", "name": "x" }
    { "cmd": "subscribe", "names": ["temp"], "mode": "change" }
    { "cmd": "unsubscribe", "names": ["temp"] }
    { "cmd": "timer", "names": ["temp"], "interval": 10 }
    { "cmd": "mdf" }

  Text commands (one a line, case insensitive command):
    USER name / PASS password, READ name, CHANGE name, WRITE name,value,
    AUTO name,CHANGE,ON|OFF, AUTO name,TIMER,secs, CREATE name,persistent
    [,type[,size]], DELETE name, LIST, MDF, HELP, NOOP, QUIT

  @param ctx The variables, users and time
  @param session The client
  @param request The request text
  @return The response
*/
std::string
handleRequest(const ApiContext &ctx, ClientSession &session, const std::string &request);

/// A JSON request (as handleRequest)
std::string
handleJsonRequest(const ApiContext &ctx, ClientSession &session, const std::string &request);

/// A text command (as handleRequest)
std::string
handleTextCommand(const ApiContext &ctx, ClientSession &session, const std::string &line);

/// A JSON request without users (as the first websocket interface)
std::string
handleWsRequest(VariableStore &store, ClientSession &session, const std::string &request, int64_t now);

/// As above for a client without subscriptions
std::string
handleWsRequest(VariableStore &store, const std::string &request, int64_t now);

} // namespace vscpvar

#endif
