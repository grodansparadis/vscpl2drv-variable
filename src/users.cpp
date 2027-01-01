// users.cpp
//
// The users that may use the websocket and text interfaces of the variable
// driver.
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

#include "users.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#include "mongoose.h"

using json = nlohmann::json;

namespace vscpvar {

const char *
accessName(Access access)
{
  switch (access) {
    case Access::None:
      return "none";
    case Access::Read:
      return "read";
    case Access::Write:
      return "write";
    case Access::Create:
      return "create";
  }
  return "none";
}

Access
accessFromRights(uint64_t rights)
{
  if (rights & RIGHT_VARIABLE_CREATE) {
    return Access::Create;
  }
  if (rights & RIGHT_VARIABLE_WRITE) {
    return Access::Write;
  }
  if (rights & RIGHT_VARIABLE_READ) {
    return Access::Read;
  }
  return Access::None;
}

static std::string
lower(std::string str)
{
  std::transform(str.begin(), str.end(), str.begin(), [](unsigned char c) { return std::tolower(c); });
  return str;
}

static uint64_t
rightOfName(const std::string &name)
{
  std::string n = lower(name);
  if (n.empty()) {
    return 0;
  }
  if ("admin" == n) {
    return ~static_cast<uint64_t>(0);
  }
  if ("user" == n) {
    return RIGHT_VARIABLE_READ;
  }
  if ("variable-read" == n) {
    return RIGHT_VARIABLE_READ;
  }
  if ("variable-write" == n) {
    return RIGHT_VARIABLE_WRITE;
  }
  if ("variable-create" == n) {
    return RIGHT_VARIABLE_CREATE;
  }
  // A number gives its bits, anything else (rights of the server drivers) nothing
  try {
    size_t pos = 0;
    uint64_t v = 0;
    if ((n.size() > 2) && ('0' == n[0]) && ('x' == n[1])) {
      v = std::stoull(n.substr(2), &pos, 16);
      return (pos == n.size() - 2) ? v : 0;
    }
    if (std::isdigit(static_cast<unsigned char>(n[0]))) {
      v = std::stoull(n, &pos, 10);
      return (pos == n.size()) ? v : 0;
    }
  }
  catch (...) {
  }
  return 0;
}

uint64_t
parseRights(const json &rights)
{
  uint64_t bits = 0;
  if (rights.is_array()) {
    for (const auto &r : rights) {
      if (r.is_string()) {
        bits |= parseRights(r);
      }
      else if (r.is_number_unsigned()) {
        bits |= r.get<uint64_t>();
      }
    }
    return bits;
  }
  if (rights.is_number_unsigned()) {
    return rights.get<uint64_t>();
  }
  if (!rights.is_string()) {
    return 0;
  }
  std::string str = rights.get<std::string>();
  std::string token;
  for (size_t i = 0; i <= str.size(); i++) {
    char c = (i < str.size()) ? str[i] : '/';
    if (('/' == c) || (',' == c) || (' ' == c) || ('\t' == c)) {
      bits |= rightOfName(token);
      token.clear();
    }
    else {
      token += c;
    }
  }
  return bits;
}

// Does ip match "address[/prefix]"?
static bool
matchesNetwork(const std::string &network, const uint8_t *ip, bool ip6)
{
  std::string addr = network;
  int prefix       = -1;
  size_t slash     = network.find('/');
  if (std::string::npos != slash) {
    addr = network.substr(0, slash);
    try {
      size_t pos = 0;
      prefix     = std::stoi(network.substr(slash + 1), &pos);
      if (pos != network.size() - slash - 1) {
        return false;
      }
    }
    catch (...) {
      return false;
    }
  }

  struct mg_addr net;
  memset(&net, 0, sizeof(net));
  if (!mg_aton(mg_str(addr.c_str()), &net) || (net.is_ip6 != ip6)) {
    return false;
  }

  int bits = ip6 ? 128 : 32;
  if (prefix < 0) {
    prefix = bits;
  }
  if (prefix > bits) {
    return false;
  }

  for (int i = 0; i < prefix; i++) {
    uint8_t mask = static_cast<uint8_t>(0x80 >> (i % 8));
    if ((net.addr.ip[i / 8] & mask) != (ip[i / 8] & mask)) {
      return false;
    }
  }
  return true;
}

bool
remoteAllowed(const std::vector<std::string> &remotes, const uint8_t *ip, bool ip6)
{
  bool haveAllow = false;
  bool allowed   = false;
  for (const auto &entry : remotes) {
    std::string e = entry;
    e.erase(std::remove_if(e.begin(), e.end(), [](unsigned char c) { return std::isspace(c); }), e.end());
    if (e.empty()) {
      continue;
    }
    bool deny = ('-' == e[0]);
    if (('-' == e[0]) || ('+' == e[0])) {
      e = e.substr(1);
    }
    bool match = matchesNetwork(e, ip, ip6);
    if (deny) {
      if (match) {
        return false; // A deny always wins
      }
    }
    else {
      haveAllow = true;
      allowed   = allowed || match;
    }
  }
  return !haveAllow || allowed;
}

std::string
passwordHash(const std::string &user, const std::string &password)
{
  std::string combined = user + ":" + password;
  mg_md5_ctx ctx;
  unsigned char digest[16];
  mg_md5_init(&ctx);
  mg_md5_update(&ctx, reinterpret_cast<const unsigned char *>(combined.data()), combined.size());
  mg_md5_final(&ctx, digest);
  static const char hex[] = "0123456789abcdef";
  std::string out;
  for (unsigned char b : digest) {
    out += hex[b >> 4];
    out += hex[b & 0x0f];
  }
  return out;
}

bool
UserList::load(const std::string &path, std::string &err)
{
  json j;
  try {
    std::ifstream in(path);
    if (!in.is_open()) {
      err = "can not open the users file '" + path + "'";
      return false;
    }
    in >> j;
  }
  catch (const std::exception &e) {
    err = "the users file '" + path + "' is not valid JSON: " + e.what();
    return false;
  }
  return loadJson(j, err);
}

bool
UserList::loadJson(const json &j, std::string &err)
{
  m_users.clear();

  if (!j.is_object() || !j.contains("users") || !j["users"].is_array()) {
    err = "the users file must have a \"users\" array";
    return false;
  }

  for (const auto &ju : j["users"]) {
    if (!ju.is_object() || !ju.contains("name") || !ju["name"].is_string() || !ju.contains("password") ||
        !ju["password"].is_string()) {
      err = "each user needs a \"name\" and a \"password\" (hash)";
      return false;
    }
    UserEntry u;
    u.name         = ju["name"].get<std::string>();
    u.passwordHash = lower(ju["password"].get<std::string>());
    if (u.name.empty()) {
      err = "a user has an empty name";
      return false;
    }
    if (ju.contains("fullname") && ju["fullname"].is_string()) {
      u.fullName = ju["fullname"].get<std::string>();
    }
    if (ju.contains("rights")) {
      u.rights = parseRights(ju["rights"]);
    }
    if (ju.contains("remotes")) {
      const json &jr = ju["remotes"];
      if (jr.is_array()) {
        for (const auto &r : jr) {
          if (r.is_string() && !r.get<std::string>().empty()) {
            u.remotes.push_back(r.get<std::string>());
          }
        }
      }
      else if (jr.is_string()) {
        // "+127.0.0.1,+192.168.1.0/24" as the server drivers also take it
        std::string str = jr.get<std::string>();
        std::string token;
        for (size_t i = 0; i <= str.size(); i++) {
          char c = (i < str.size()) ? str[i] : ',';
          if ((',' == c) || (';' == c)) {
            if (!token.empty()) {
              u.remotes.push_back(token);
            }
            token.clear();
          }
          else {
            token += c;
          }
        }
      }
    }
    for (const auto &other : m_users) {
      if (other.name == u.name) {
        err = "the user '" + u.name + "' is in the users file more than once";
        return false;
      }
    }
    m_users.push_back(u);
  }

  return true;
}

std::optional<UserEntry>
UserList::check(const std::string &user, const std::string &password) const
{
  std::string hash = passwordHash(user, password);
  for (const auto &u : m_users) {
    if (u.name != user) {
      continue;
    }
    unsigned char diff = (u.passwordHash.size() == hash.size()) ? 0 : 1;
    for (size_t i = 0; i < hash.size(); i++) {
      diff |= static_cast<unsigned char>(hash[i] ^ ((i < u.passwordHash.size()) ? u.passwordHash[i] : 0));
    }
    if (0 == diff) {
      return u;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

} // namespace vscpvar
