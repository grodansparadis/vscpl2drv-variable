// users.h
//
// The users that may use the websocket and text interfaces of the variable
// driver. They are read from a users file in the format the VSCP server
// drivers (vscpl2drv-tcpipsrv, vscpl2drv-websocksrv) use, so the same file
// and the same passwords can be shared.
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

#ifndef VSCPL2DRV_VARIABLE_USERS_H
#define VSCPL2DRV_VARIABLE_USERS_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace vscpvar {

/*!
  Rights bits of the users file for the variable driver. They are in a
  nibble the server drivers do not use, so a users file shared with them
  gets no new meaning there ("variable-read" is an unknown name for them,
  which gives no right).
*/
constexpr uint64_t RIGHT_VARIABLE_READ   = 0x0000000000000100; ///< "variable-read"
constexpr uint64_t RIGHT_VARIABLE_WRITE  = 0x0000000000000200; ///< "variable-write"
constexpr uint64_t RIGHT_VARIABLE_CREATE = 0x0000000000000400; ///< "variable-create"

/// What a client may do. Each level includes the ones below it.
enum class Access : int {
  None   = 0, ///< Not logged in (or no right): may only log in
  Read   = 1, ///< list, get, mdf, subscribe, timer reports
  Write  = 2, ///< Also write ("rw") variables
  Create = 3  ///< Also create and delete variables
};

const char *
accessName(Access access);

/*!
  The access the rights give: "variable-create" gives Create, else
  "variable-write" gives Write, else "variable-read" gives Read. "admin"
  (all bits set) gives Create, "user" gives Read.
*/
Access
accessFromRights(uint64_t rights);

/// One user of the users file
struct UserEntry {
  std::string name;
  std::string passwordHash; ///< MD5 (hex) of "name:password"
  std::string fullName;
  uint64_t rights = 0;
  /*!
    Where the user may connect from: "+192.168.1.0/24" (allowed),
    "-192.168.1.13" (not allowed), IPv4 or IPv6, with an optional prefix
    length. An entry without a sign allows. Empty: from anywhere.
  */
  std::vector<std::string> remotes;
};

/*!
  Parse rights: an array of names, or names separated by '/', ',' or
  spaces. Known names: admin, user, variable-read, variable-write,
  variable-create; a number (decimal or 0x hex) is taken as bits; other
  names (the rights of the server drivers) are ignored.
*/
uint64_t
parseRights(const nlohmann::json &rights);

/*!
  Is a client at this address allowed by the remotes list?
  @param remotes The list of a user
  @param ip The address of the client: 4 bytes (IPv4) or 16 (IPv6)
  @param ip6 True for IPv6
*/
bool
remoteAllowed(const std::vector<std::string> &remotes, const uint8_t *ip, bool ip6);

/// The password hash the users file holds: MD5 (hex) of "user:password"
std::string
passwordHash(const std::string &user, const std::string &password);

class UserList {

public:
  /*!
    Read a users file
    @param path The file ("path-users" in the configuration)
    @param err Set to a description on failure
    @return true on success
  */
  bool load(const std::string &path, std::string &err);

  /// As load, from the JSON content of a users file
  bool loadJson(const nlohmann::json &j, std::string &err);

  bool empty() const { return m_users.empty(); }
  size_t size() const { return m_users.size(); }

  /*!
    Check a login. The password is compared without leaking where it
    differs.
    @return the user if the name and password are right, else nothing
  */
  std::optional<UserEntry> check(const std::string &user, const std::string &password) const;

private:
  std::vector<UserEntry> m_users;
};

} // namespace vscpvar

#endif
