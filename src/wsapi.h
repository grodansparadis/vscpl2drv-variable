// wsapi.h
//
// The requests of the websocket interface: JSON text in, JSON text out.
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

#include "varstore.h"

#include <cstdint>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

namespace vscpvar {

/// A variable as the websocket interface describes it
nlohmann::json
variableToJson(const Variable &var);

/// What one websocket client has subscribed to
struct WsSession {
  bool all         = false; ///< All variables
  std::set<std::string> names;
  bool everyUpdate = false; ///< Also updates that give the same value

  bool subscribed() const { return all || !names.empty(); }

  /// Should an update of this variable be pushed to the client?
  bool wants(const std::string &name, bool changed) const
  {
    return (changed || everyUpdate) && (all || names.count(name));
  }
};

/*!
  The message pushed to subscribed clients when a variable is updated:
    { "event": "update", "changed": true, "variable": { ... } }
  @param variable The variable as variableToJson() describes it
  @param changed false if the update gave the same value as before
*/
std::string
updateNotification(const nlohmann::json &variable, bool changed);

/*!
  Handle one websocket request.

  Requests (JSON objects; "id" is optional and is echoed in the response):

    { "id": 1, "cmd": "list" }
    { "id": 2, "cmd": "get", "name": "temp" }
    { "id": 3, "cmd": "set", "name": "setpoint", "value": 22 }
    { "id": 4, "cmd": "mdf" }
    { "id": 5, "cmd": "subscribe", "names": ["temp"], "mode": "change" }
    { "id": 6, "cmd": "unsubscribe", "names": ["temp"] }

  Responses have "ok": true and the data, or "ok": false and an "error".
  subscribe/unsubscribe change the session of the client.

  @param store The variables
  @param session The subscriptions of the client
  @param request The request text
  @param now UTC seconds (time of a set)
  @return The response text
*/
std::string
handleWsRequest(VariableStore &store, WsSession &session, const std::string &request, int64_t now);

/// As above for a client without subscriptions
std::string
handleWsRequest(VariableStore &store, const std::string &request, int64_t now);

} // namespace vscpvar

#endif
