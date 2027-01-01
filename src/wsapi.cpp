// wsapi.cpp
//
// The requests of the websocket and text interfaces: JSON requests, text
// commands, logins and subscriptions.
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
//

#include "wsapi.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <sstream>
#include <vector>

using json = nlohmann::json;

namespace vscpvar {

/// Failed logins before the client is disconnected
static const int MAX_FAILED_LOGINS = 3;

/// Longest timer report interval (one day)
static const int64_t MAX_TIMER_INTERVAL = 86400;

///////////////////////////////////////////////////////////////////////////////
//                              Formatting
///////////////////////////////////////////////////////////////////////////////

std::string
isoTime(int64_t utcSeconds)
{
  if (0 == utcSeconds) {
    return "";
  }
  time_t t = static_cast<time_t>(utcSeconds);
  struct tm tmv;
#ifdef WIN32
  gmtime_s(&tmv, &t);
#else
  gmtime_r(&t, &tmv);
#endif
  char buf[32];
  strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);
  return buf;
}

static json
timeOrNull(int64_t utcSeconds)
{
  return utcSeconds ? json(utcSeconds) : json(nullptr);
}

static json
isoOrNull(int64_t utcSeconds)
{
  return utcSeconds ? json(isoTime(utcSeconds)) : json(nullptr);
}

json
variableToJson(const Variable &var)
{
  json j;
  j["name"]  = var.name;
  j["type"]  = varTypeName(var.value.type());
  if (VarType::String == var.value.type()) {
    j["size"] = var.size();
  }
  j["value"]       = var.value.toJson();
  j["access"]      = var.writable ? "rw" : "r";
  j["persistent"]  = var.persistent;
  j["offset"]      = var.offset;
  j["updates"]     = var.updates;
  j["updated"]     = timeOrNull(var.lastUpdate);
  j["changed"]     = timeOrNull(var.lastChange);
  j["update-time"] = isoOrNull(var.lastUpdate);
  j["change-time"] = isoOrNull(var.lastChange);
  if (var.created) {
    j["created"] = true;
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

static std::string
quoteText(const std::string &str)
{
  std::string out = "\"";
  for (char c : str) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        out += c;
        break;
    }
  }
  out += "\"";
  return out;
}

// The reverse of quoteText. A value that does not start with '"' is taken
// as it is.
static bool
unquoteText(const std::string &str, std::string &out)
{
  out.clear();
  if (str.empty() || ('"' != str[0])) {
    out = str;
    return true;
  }
  for (size_t i = 1; i < str.size(); i++) {
    char c = str[i];
    if ('"' == c) {
      return (i == str.size() - 1); // Nothing may follow the closing quote
    }
    if ('\\' == c) {
      if (++i >= str.size()) {
        return false;
      }
      switch (str[i]) {
        case 'r':
          out += '\r';
          break;
        case 'n':
          out += '\n';
          break;
        case 't':
          out += '\t';
          break;
        default:
          out += str[i];
          break;
      }
      continue;
    }
    out += c;
  }
  return false; // No closing quote
}

std::string
textValue(const Variable &var)
{
  if (VarType::String == var.value.type()) {
    return quoteText(var.value.toString());
  }
  return var.value.toString();
}

std::string
updateNotification(const json &variable, bool changed)
{
  json j = { { "event", "update" }, { "changed", changed }, { "variable", variable } };
  return j.dump();
}

std::string
pushMessage(const std::string &event, const Variable &var, bool changed, bool text)
{
  if (text) {
    if ("update" == event) {
      return "AUTO " + var.name + ",CHANGE," + textValue(var) + "," + isoTime(var.lastChange) + "\r\n";
    }
    if ("timer" == event) {
      return "AUTO " + var.name + ",TIMER," + textValue(var) + "," + isoTime(var.lastChange) + "\r\n";
    }
    if ("created" == event) {
      return "CREATED " + var.name + "\r\n";
    }
    return "DELETED " + var.name + "\r\n";
  }

  if ("update" == event) {
    return updateNotification(variableToJson(var), changed);
  }
  if ("deleted" == event) {
    return json({ { "event", "deleted" }, { "name", var.name } }).dump();
  }
  return json({ { "event", event }, { "variable", variableToJson(var) } }).dump();
}

///////////////////////////////////////////////////////////////////////////////
//                                 Login
///////////////////////////////////////////////////////////////////////////////

static bool
haveUsers(const ApiContext &ctx)
{
  return (nullptr != ctx.users) && !ctx.users->empty();
}

Access
clientAccess(const ApiContext &ctx, const ClientSession &session)
{
  if (!haveUsers(ctx)) {
    return Access::Write; // No users: read and write, no create or delete
  }
  return session.access;
}

bool
loginClient(const ApiContext &ctx, ClientSession &session, const std::string &user, const std::string &password,
            std::string &err)
{
  if (!haveUsers(ctx)) {
    return true; // Nothing to log in to
  }

  auto entry = ctx.users->check(user, password);
  if (entry && (nullptr != ctx.ip) && !remoteAllowed(entry->remotes, ctx.ip, ctx.ip6)) {
    entry.reset(); // Same answer as a wrong password: do not tell what was wrong
  }
  if (!entry) {
    session.failedLogins++;
    if (session.failedLogins >= MAX_FAILED_LOGINS) {
      session.closeRequested = true;
    }
    err = "wrong user or password";
    return false;
  }

  Access access = accessFromRights(entry->rights);
  if (Access::None == access) {
    err = "the user '" + user + "' has no variable rights";
    return false;
  }

  session.user         = entry->name;
  session.access       = access;
  session.failedLogins = 0;
  return true;
}

static std::string
needs(Access level)
{
  switch (level) {
    case Access::Read:
      return "log in first (or the user needs the variable-read right)";
    case Access::Write:
      return "permission denied: needs the variable-write right";
    case Access::Create:
      return "permission denied: needs the variable-create right";
    default:
      return "permission denied";
  }
}

static bool
allowed(const ApiContext &ctx, const ClientSession &session, Access level)
{
  return static_cast<int>(clientAccess(ctx, session)) >= static_cast<int>(level);
}

///////////////////////////////////////////////////////////////////////////////
//                              Shared helpers
///////////////////////////////////////////////////////////////////////////////

static std::string
setResultText(SetResult res, const std::string &name)
{
  switch (res) {
    case SetResult::Ok:
      return "";
    case SetResult::NoSuchVariable:
      return "no variable '" + name + "'";
    case SetResult::ReadOnly:
      return "variable '" + name + "' is read only";
    case SetResult::InvalidValue:
      return "the value is not valid for variable '" + name + "'";
  }
  return "failed";
}

static std::string
createResultText(CreateResult res, const VariableSpec &spec)
{
  switch (res) {
    case CreateResult::Ok:
      return "";
    case CreateResult::InvalidName:
      return "a name must be 1-64 characters (letters, digits, '_', '-', '.')";
    case CreateResult::Exists:
      return "there is already a variable '" + spec.name + "'";
    case CreateResult::InvalidType:
      return "unknown type";
    case CreateResult::InvalidSize:
      return "the size of a string must be 1 to " + std::to_string(STRING_MAX_SIZE);
    case CreateResult::InvalidValue:
      return "the value is not valid for the type";
    case CreateResult::NoRoom:
      return "no room left in register space";
  }
  return "failed";
}

static std::string
removeResultText(RemoveResult res, const std::string &name)
{
  switch (res) {
    case RemoveResult::Ok:
      return "";
    case RemoveResult::NoSuchVariable:
      return "no variable '" + name + "'";
    case RemoveResult::Configured:
      return "variable '" + name + "' is in the configuration and can not be deleted";
  }
  return "failed";
}

// Subscribe to updates of names (empty: all). Fails, changing nothing,
// if a name is unknown.
static bool
subscribeNames(const ApiContext &ctx, ClientSession &session, const std::vector<std::string> &names,
               std::string &err)
{
  for (const auto &name : names) {
    if (!ctx.store->get(name)) {
      err = "no variable '" + name + "'";
      return false;
    }
  }
  if (names.empty()) {
    session.all = true;
    session.names.clear();
  }
  else if (!session.all) {
    session.names.insert(names.begin(), names.end());
  }
  return true;
}

static bool
unsubscribeNames(ClientSession &session, const std::vector<std::string> &names, std::string &err)
{
  if (names.empty()) {
    session.all = false;
    session.names.clear();
    return true;
  }
  if (session.all) {
    err = "subscribed to all variables: unsubscribe all to stop";
    return false;
  }
  for (const auto &name : names) {
    session.names.erase(name);
  }
  return true;
}

// Timer reports for names (empty: all). interval 0 stops them.
static bool
setTimers(const ApiContext &ctx, ClientSession &session, const std::vector<std::string> &names, int64_t interval,
          std::string &err)
{
  if ((interval < 0) || (interval > MAX_TIMER_INTERVAL)) {
    err = "the interval must be 0 (off) to " + std::to_string(MAX_TIMER_INTERVAL) + " seconds";
    return false;
  }
  for (const auto &name : names) {
    if ((0 != interval) && !ctx.store->get(name)) {
      err = "no variable '" + name + "'";
      return false;
    }
  }
  std::vector<std::string> keys = names.empty() ? std::vector<std::string>{ "*" } : names;
  for (const auto &key : keys) {
    if (0 == interval) {
      session.timers.erase(key);
    }
    else {
      session.timers[key] = { interval, ctx.steadyNow + static_cast<double>(interval) };
    }
  }
  return true;
}

///////////////////////////////////////////////////////////////////////////////
//                              JSON requests
///////////////////////////////////////////////////////////////////////////////

// Variable names of a request: "names" (array) or "name". Empty: all variables.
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
subscriptionJson(const ClientSession &session)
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

static json
timersJson(const ClientSession &session)
{
  json j = json::object();
  for (const auto &item : session.timers) {
    j[item.first] = item.second.interval;
  }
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

static json
allVariables(const ApiContext &ctx)
{
  json list = json::array();
  for (const auto &name : ctx.store->names()) {
    auto var = ctx.store->get(name);
    if (var) {
      list.push_back(variableToJson(*var));
    }
  }
  return list;
}

std::string
handleJsonRequest(const ApiContext &ctx, ClientSession &session, const std::string &request)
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

  if ("login" == cmd) {
    if (!req.contains("user") || !req["user"].is_string() || !req.contains("password") ||
        !req["password"].is_string()) {
      return errorResponse(id, "'user' and 'password' are needed");
    }
    std::string err;
    if (!loginClient(ctx, session, req["user"].get<std::string>(), req["password"].get<std::string>(), err)) {
      return errorResponse(id, err);
    }
    resp["user"]   = session.user;
    resp["access"] = accessName(clientAccess(ctx, session));
    return resp.dump();
  }

  static const std::set<std::string> known = { "list",  "get",    "set",   "mdf",    "subscribe",
                                               "unsubscribe", "timer", "create", "delete" };
  if (!known.count(cmd)) {
    return errorResponse(id, "unknown 'cmd' '" + cmd +
                               "' (login, list, get, set, create, delete, subscribe, unsubscribe, timer or mdf)");
  }

  Access level = Access::Read;
  if ("set" == cmd) {
    level = Access::Write;
  }
  else if (("create" == cmd) || ("delete" == cmd)) {
    level = Access::Create;
  }
  if (!allowed(ctx, session, level)) {
    return errorResponse(id, needs(level));
  }

  if ("list" == cmd) {
    resp["variables"] = allVariables(ctx);
    return resp.dump();
  }

  if ("mdf" == cmd) {
    resp["mdf"] = ctx.store->mdf();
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
    if (!subscribeNames(ctx, session, names, err)) {
      return errorResponse(id, err);
    }
    session.everyUpdate = everyUpdate;
    session.textPush    = false;

    // The current values, so the client needs no get before the updates
    resp.update(subscriptionJson(session));
    if (names.empty()) {
      resp["variables"] = allVariables(ctx);
    }
    else {
      resp["variables"] = json::array();
      for (const auto &name : names) {
        auto var = ctx.store->get(name);
        if (var) {
          resp["variables"].push_back(variableToJson(*var));
        }
      }
    }
    return resp.dump();
  }

  if ("unsubscribe" == cmd) {
    std::vector<std::string> names;
    std::string err;
    if (!requestNames(req, names, err) || !unsubscribeNames(session, names, err)) {
      return errorResponse(id, err);
    }
    resp.update(subscriptionJson(session));
    return resp.dump();
  }

  if ("timer" == cmd) {
    std::vector<std::string> names;
    std::string err;
    if (!requestNames(req, names, err)) {
      return errorResponse(id, err);
    }
    if (!req.contains("interval") || !req["interval"].is_number_integer()) {
      return errorResponse(id, "'interval' (seconds, 0 to stop) is missing");
    }
    if (!setTimers(ctx, session, names, req["interval"].get<int64_t>(), err)) {
      return errorResponse(id, err);
    }
    session.textPush = false;
    resp["timers"]   = timersJson(session);
    return resp.dump();
  }

  if (!req.contains("name") || !req["name"].is_string()) {
    return errorResponse(id, "'name' is missing");
  }
  std::string name = req["name"].get<std::string>();

  if ("create" == cmd) {
    VariableSpec spec;
    spec.name        = name;
    std::string type = "double";
    if (req.contains("type")) {
      if (!req["type"].is_string()) {
        return errorResponse(id, "'type' must be a string");
      }
      type = req["type"].get<std::string>();
    }
    if (!parseVarType(type, spec.type)) {
      return errorResponse(id, "unknown type '" + type + "'");
    }
    if (req.contains("size")) {
      if (!req["size"].is_number_unsigned()) {
        return errorResponse(id, "'size' must be a number of bytes");
      }
      spec.stringSize = req["size"].get<size_t>();
    }
    if (req.contains("persistent")) {
      if (!req["persistent"].is_boolean()) {
        return errorResponse(id, "'persistent' must be true or false");
      }
      spec.persistent = req["persistent"].get<bool>();
    }
    if (req.contains("description") && req["description"].is_string()) {
      spec.description = req["description"].get<std::string>();
    }
    if (req.contains("unit") && req["unit"].is_string()) {
      spec.unit = req["unit"].get<std::string>();
    }
    if (req.contains("value")) {
      spec.value = req["value"];
    }
    CreateResult res = ctx.store->create(spec, ctx.now);
    if (CreateResult::Ok != res) {
      return errorResponse(id, createResultText(res, spec));
    }
  }
  else if ("delete" == cmd) {
    RemoveResult res = ctx.store->remove(name);
    if (RemoveResult::Ok != res) {
      return errorResponse(id, removeResultText(res, name));
    }
    session.forget(name);
    return resp.dump();
  }
  else if ("set" == cmd) {
    if (!req.contains("value")) {
      return errorResponse(id, "'value' is missing");
    }
    SetResult res = ctx.store->setValueChecked(name, req["value"], ctx.now);
    if (SetResult::Ok != res) {
      return errorResponse(id, setResultText(res, name));
    }
  }

  auto var = ctx.store->get(name);
  if (!var) {
    return errorResponse(id, "no variable '" + name + "'");
  }
  resp["variable"] = variableToJson(*var);
  return resp.dump();
}

///////////////////////////////////////////////////////////////////////////////
//                              Text commands
///////////////////////////////////////////////////////////////////////////////

static const char *TEXT_OK = "+OK - Success.\r\n";

static std::string
textError(const std::string &msg)
{
  return "-OK - " + msg + "\r\n";
}

static std::string
trim(const std::string &str)
{
  size_t a = str.find_first_not_of(" \t\r\n");
  if (std::string::npos == a) {
    return "";
  }
  size_t b = str.find_last_not_of(" \t\r\n");
  return str.substr(a, b - a + 1);
}

static std::string
upper(std::string str)
{
  std::transform(str.begin(), str.end(), str.begin(), [](unsigned char c) { return std::toupper(c); });
  return str;
}

// Split on commas, at most 'max' parts (the last part keeps its commas)
static std::vector<std::string>
splitArgs(const std::string &args, size_t max)
{
  std::vector<std::string> parts;
  size_t start = 0;
  while (parts.size() + 1 < max) {
    size_t comma = args.find(',', start);
    if (std::string::npos == comma) {
      break;
    }
    parts.push_back(trim(args.substr(start, comma - start)));
    start = comma + 1;
  }
  parts.push_back(trim(args.substr(start)));
  return parts;
}

static bool
parseYesNo(const std::string &str, bool &value)
{
  std::string u = upper(str);
  if (("YES" == u) || ("TRUE" == u) || ("1" == u) || ("Y" == u)) {
    value = true;
    return true;
  }
  if (("NO" == u) || ("FALSE" == u) || ("0" == u) || ("N" == u)) {
    value = false;
    return true;
  }
  return false;
}

static const char *TEXT_HELP =
  "USER name             - Log in, then PASS\r\n"
  "PASS password         - Password of the user\r\n"
  "LIST                  - The variables: name,type,access,persistent\r\n"
  "READ name             - Value of a variable\r\n"
  "CHANGE name           - When the value last changed (ISO 8601, UTC)\r\n"
  "WRITE name,value      - Write a variable (strings may be quoted)\r\n"
  "AUTO name,CHANGE,ON   - Report the variable when it changes (name * for all)\r\n"
  "AUTO name,CHANGE,OFF  - Stop reporting changes\r\n"
  "AUTO name,TIMER,secs  - Report the variable every secs seconds, 0 to stop\r\n"
  "CREATE name,persistent[,type[,size]] - Create a variable (persistent yes/no)\r\n"
  "DELETE name           - Delete a created variable\r\n"
  "MDF                   - The MDF of the driver\r\n"
  "NOOP                  - Nothing\r\n"
  "QUIT                  - Close the connection\r\n";

std::string
handleTextCommand(const ApiContext &ctx, ClientSession &session, const std::string &line)
{
  std::string str = trim(line);
  if (str.empty()) {
    return "";
  }

  size_t sp        = str.find_first_of(" \t");
  std::string cmd  = upper(str.substr(0, sp));
  std::string args = (std::string::npos == sp) ? "" : trim(str.substr(sp + 1));

  if ("NOOP" == cmd) {
    return TEXT_OK;
  }
  if ("QUIT" == cmd) {
    session.closeRequested = true;
    return "+OK - Connection closed by client.\r\n";
  }
  if ("HELP" == cmd) {
    return std::string(TEXT_HELP) + TEXT_OK;
  }

  if ("USER" == cmd) {
    if (args.empty()) {
      return textError("USER needs a user name");
    }
    session.pendingUser = args;
    return "+OK - Password please.\r\n";
  }
  if ("PASS" == cmd) {
    if (session.pendingUser.empty()) {
      return textError("USER first");
    }
    std::string user = session.pendingUser;
    session.pendingUser.clear();
    std::string err;
    if (!loginClient(ctx, session, user, args, err)) {
      return textError(err);
    }
    return "+OK - Logged in (" + std::string(accessName(clientAccess(ctx, session))) + ").\r\n";
  }

  static const std::set<std::string> known = { "LIST",  "READ",   "CHANGE", "WRITE", "AUTO",
                                               "CREATE", "DELETE", "MDF" };
  if (!known.count(cmd)) {
    return textError("unknown command '" + cmd + "' (HELP lists the commands)");
  }

  Access level = Access::Read;
  if ("WRITE" == cmd) {
    level = Access::Write;
  }
  else if (("CREATE" == cmd) || ("DELETE" == cmd)) {
    level = Access::Create;
  }
  if (!allowed(ctx, session, level)) {
    return textError(needs(level));
  }

  if ("LIST" == cmd) {
    std::string out;
    for (const auto &name : ctx.store->names()) {
      auto var = ctx.store->get(name);
      if (var) {
        out += var->name + "," + varTypeName(var->value.type()) + "," + (var->writable ? "rw" : "r") + "," +
               (var->persistent ? "yes" : "no") + "\r\n";
      }
    }
    return out + TEXT_OK;
  }

  if ("MDF" == cmd) {
    std::string mdf = ctx.store->mdf();
    std::string out;
    std::istringstream in(mdf);
    std::string l;
    while (std::getline(in, l)) {
      out += l + "\r\n";
    }
    return out + TEXT_OK;
  }

  if (("READ" == cmd) || ("CHANGE" == cmd)) {
    auto var = ctx.store->get(args);
    if (!var) {
      return textError("no variable '" + args + "'");
    }
    if ("READ" == cmd) {
      return textValue(*var) + "\r\n" + TEXT_OK;
    }
    return (var->lastChange ? isoTime(var->lastChange) : std::string("never")) + "\r\n" + TEXT_OK;
  }

  if ("WRITE" == cmd) {
    std::vector<std::string> parts = splitArgs(args, 2);
    if (2 != parts.size()) {
      return textError("WRITE name,value");
    }
    std::string value;
    if (!unquoteText(parts[1], value)) {
      return textError("the value has an unterminated or misplaced quote");
    }
    SetResult res = ctx.store->setValueChecked(parts[0], json(value), ctx.now);
    if (SetResult::Ok != res) {
      return textError(setResultText(res, parts[0]));
    }
    return TEXT_OK;
  }

  if ("DELETE" == cmd) {
    RemoveResult res = ctx.store->remove(args);
    if (RemoveResult::Ok != res) {
      return textError(removeResultText(res, args));
    }
    session.forget(args);
    return TEXT_OK;
  }

  if ("CREATE" == cmd) {
    std::vector<std::string> parts = splitArgs(args, 4);
    if ((parts.size() < 2) || parts[0].empty()) {
      return textError("CREATE name,persistent[,type[,size]]");
    }
    VariableSpec spec;
    spec.name = parts[0];
    if (!parseYesNo(parts[1], spec.persistent)) {
      return textError("persistent must be yes or no");
    }
    std::string type = ((parts.size() > 2) && !parts[2].empty()) ? parts[2] : "double";
    if (!parseVarType(type, spec.type)) {
      return textError("unknown type '" + type + "'");
    }
    if (parts.size() > 3) {
      try {
        size_t pos      = 0;
        spec.stringSize = std::stoul(parts[3], &pos);
        if (pos != parts[3].size()) {
          return textError("the size must be a number of bytes");
        }
      }
      catch (...) {
        return textError("the size must be a number of bytes");
      }
    }
    CreateResult res = ctx.store->create(spec, ctx.now);
    if (CreateResult::Ok != res) {
      return textError(createResultText(res, spec));
    }
    return TEXT_OK;
  }

  // AUTO name,CHANGE,ON|OFF  or  AUTO name,TIMER,secs
  std::vector<std::string> parts = splitArgs(args, 3);
  if (3 != parts.size()) {
    return textError("AUTO name,CHANGE,ON|OFF or AUTO name,TIMER,secs");
  }
  std::vector<std::string> names;
  if ("*" != parts[0]) {
    names.push_back(parts[0]);
  }
  std::string what = upper(parts[1]);
  std::string err;
  if ("CHANGE" == what) {
    bool on;
    std::string u = upper(parts[2]);
    if (("ON" == u) || ("OFF" == u)) {
      on = ("ON" == u);
    }
    else if (!parseYesNo(parts[2], on)) {
      return textError("AUTO name,CHANGE,ON or OFF");
    }
    bool ok = on ? subscribeNames(ctx, session, names, err) : unsubscribeNames(session, names, err);
    if (!ok) {
      return textError(err);
    }
  }
  else if ("TIMER" == what) {
    int64_t secs = 0;
    try {
      size_t pos = 0;
      secs       = std::stoll(parts[2], &pos);
      if (pos != parts[2].size()) {
        return textError("AUTO name,TIMER,secs (secs a number, 0 to stop)");
      }
    }
    catch (...) {
      return textError("AUTO name,TIMER,secs (secs a number, 0 to stop)");
    }
    if (!setTimers(ctx, session, names, secs, err)) {
      return textError(err);
    }
  }
  else {
    return textError("AUTO name,CHANGE,ON|OFF or AUTO name,TIMER,secs");
  }
  session.textPush = true;
  return TEXT_OK;
}

///////////////////////////////////////////////////////////////////////////////
//                                Requests
///////////////////////////////////////////////////////////////////////////////

std::string
handleRequest(const ApiContext &ctx, ClientSession &session, const std::string &request)
{
  size_t first = request.find_first_not_of(" \t\r\n");
  if ((std::string::npos != first) && ('{' == request[first])) {
    return handleJsonRequest(ctx, session, request);
  }

  // One or more text lines
  std::string out;
  std::istringstream in(request);
  std::string line;
  while (std::getline(in, line)) {
    out += handleTextCommand(ctx, session, line);
    if (session.closeRequested) {
      break;
    }
  }
  return out;
}

std::string
handleWsRequest(VariableStore &store, ClientSession &session, const std::string &request, int64_t now)
{
  ApiContext ctx;
  ctx.store = &store;
  ctx.now   = now;
  return handleJsonRequest(ctx, session, request);
}

std::string
handleWsRequest(VariableStore &store, const std::string &request, int64_t now)
{
  ClientSession session;
  return handleWsRequest(store, session, request, now);
}

} // namespace vscpvar
