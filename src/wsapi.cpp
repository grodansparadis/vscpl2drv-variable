// wsapi.cpp
//
// The requests of the websocket interface: JSON text in, JSON text out.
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

#include "wsapi.h"

using json = nlohmann::json;

namespace vscpvar {

json
variableToJson(const Variable &var)
{
  json j;
  j["name"]       = var.name;
  j["type"]       = varTypeName(var.value.type());
  j["value"]      = var.value.toJson();
  j["access"]     = var.writable ? "rw" : "r";
  j["persistent"] = var.persistent;
  j["offset"]     = var.offset;
  j["updates"]    = var.updates;
  if (var.lastUpdate) {
    j["updated"] = var.lastUpdate;
  }
  else {
    j["updated"] = nullptr;
  }
  if (!var.unit.empty()) {
    j["unit"] = var.unit;
  }
  if (!var.description.empty()) {
    j["description"] = var.description;
  }
  if (var.aggregate) {
    j["aggregate"] = { { "variable", var.aggregate->sourceName },
                       { "function", aggFunctionName(var.aggregate->function) },
                       { "period", var.aggregate->periodSec } };
  }
  return j;
}

std::string
updateNotification(const json &variable, bool changed)
{
  json j = { { "event", "update" }, { "changed", changed }, { "variable", variable } };
  return j.dump();
}

// Variable names of a subscribe/unsubscribe request: "names" (array) or
// "name". Empty: all variables.
static bool
requestNames(const json &req, std::vector<std::string> &names, std::string &err)
{
  if (req.contains("name")) {
    if (!req["name"].is_string()) {
      err = "'name' must be a string";
      return false;
    }
    names.push_back(req["name"].get<std::string>());
  }
  if (req.contains("names")) {
    if (!req["names"].is_array()) {
      err = "'names' must be an array of variable names";
      return false;
    }
    for (const auto &n : req["names"]) {
      if (!n.is_string()) {
        err = "'names' must be an array of variable names";
        return false;
      }
      names.push_back(n.get<std::string>());
    }
  }
  return true;
}

static json
subscriptionJson(const WsSession &session)
{
  json j;
  if (session.all) {
    j["subscribed"] = "*";
  }
  else {
    j["subscribed"] = json(session.names);
  }
  j["mode"] = session.everyUpdate ? "update" : "change";
  return j;
}

static std::string
errorResponse(const json &id, const std::string &error)
{
  json j = { { "ok", false }, { "error", error } };
  if (!id.is_null()) {
    j["id"] = id;
  }
  return j.dump();
}

std::string
handleWsRequest(VariableStore &store, const std::string &request, int64_t now)
{
  WsSession session;
  return handleWsRequest(store, session, request, now);
}

std::string
handleWsRequest(VariableStore &store, WsSession &session, const std::string &request, int64_t now)
{
  json req;
  try {
    req = json::parse(request);
  }
  catch (...) {
    return errorResponse(nullptr, "the request is not valid JSON");
  }

  if (!req.is_object()) {
    return errorResponse(nullptr, "the request must be a JSON object");
  }

  json id = req.contains("id") ? req["id"] : json(nullptr);

  if (!req.contains("cmd") || !req["cmd"].is_string()) {
    return errorResponse(id, "'cmd' is missing");
  }
  std::string cmd = req["cmd"].get<std::string>();

  json resp = { { "ok", true } };
  if (!id.is_null()) {
    resp["id"] = id;
  }

  if ("list" == cmd) {
    resp["variables"] = json::array();
    for (const auto &name : store.names()) {
      auto var = store.get(name);
      if (var) {
        resp["variables"].push_back(variableToJson(*var));
      }
    }
    return resp.dump();
  }

  if ("mdf" == cmd) {
    resp["mdf"] = store.mdf();
    return resp.dump();
  }

  if ("subscribe" == cmd) {
    std::vector<std::string> names;
    std::string err;
    if (!requestNames(req, names, err)) {
      return errorResponse(id, err);
    }
    bool everyUpdate = session.everyUpdate;
    if (req.contains("mode")) {
      std::string mode = req["mode"].is_string() ? req["mode"].get<std::string>() : "";
      if ("change" == mode) {
        everyUpdate = false;
      }
      else if ("update" == mode) {
        everyUpdate = true;
      }
      else {
        return errorResponse(id, "'mode' must be \"change\" or \"update\"");
      }
    }
    // Check all names before changing anything
    std::vector<Variable> vars;
    if (names.empty()) {
      for (const auto &name : store.names()) {
        auto var = store.get(name);
        if (var) {
          vars.push_back(*var);
        }
      }
    }
    for (const auto &name : names) {
      auto var = store.get(name);
      if (!var) {
        return errorResponse(id, "no variable '" + name + "'");
      }
      vars.push_back(*var);
    }

    session.everyUpdate = everyUpdate;
    if (names.empty()) {
      session.all = true;
      session.names.clear();
    }
    else if (!session.all) {
      session.names.insert(names.begin(), names.end());
    }

    // The current values, so the client needs no get before the updates
    resp.update(subscriptionJson(session));
    resp["variables"] = json::array();
    for (const auto &var : vars) {
      resp["variables"].push_back(variableToJson(var));
    }
    return resp.dump();
  }

  if ("unsubscribe" == cmd) {
    std::vector<std::string> names;
    std::string err;
    if (!requestNames(req, names, err)) {
      return errorResponse(id, err);
    }
    if (names.empty()) {
      session.all = false;
      session.names.clear();
    }
    else if (session.all) {
      return errorResponse(id, "subscribed to all variables: unsubscribe without names to stop");
    }
    else {
      for (const auto &name : names) {
        session.names.erase(name);
      }
    }
    resp.update(subscriptionJson(session));
    return resp.dump();
  }

  if (("get" != cmd) && ("set" != cmd)) {
    return errorResponse(id, "unknown 'cmd' '" + cmd + "' (list, get, set, subscribe, unsubscribe or mdf)");
  }

  if (!req.contains("name") || !req["name"].is_string()) {
    return errorResponse(id, "'name' is missing");
  }
  std::string name = req["name"].get<std::string>();

  if ("set" == cmd) {
    if (!req.contains("value")) {
      return errorResponse(id, "'value' is missing");
    }
    switch (store.setValueChecked(name, req["value"], now)) {
      case SetResult::Ok:
        break;
      case SetResult::NoSuchVariable:
        return errorResponse(id, "no variable '" + name + "'");
      case SetResult::ReadOnly:
        return errorResponse(id, "variable '" + name + "' is read only");
      case SetResult::InvalidValue:
        return errorResponse(id, "the value is not valid for variable '" + name + "'");
    }
  }

  auto var = store.get(name);
  if (!var) {
    return errorResponse(id, "no variable '" + name + "'");
  }
  resp["variable"] = variableToJson(*var);
  return resp.dump();
}

} // namespace vscpvar
