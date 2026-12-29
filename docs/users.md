# Users and rights

Clients of the [websocket](./websocket.md) and [text](./text.md) interfaces log in as a user when the configuration has a users file:

```json
"path-users" : "/etc/vscp/users.json"
```

The file has the format the VSCP server drivers (vscpl2drv-tcpipsrv, vscpl2drv-websocksrv) use, so the users file of the daemon's server drivers can be used, with the same passwords:

```json
{
  "users" : [
    {
      "name" : "admin",
      "password" : "2d1e4f91dae49cd08eaba2293e422273",
      "fullname" : "Super user",
      "rights" : "admin",
      "remotes" : [ "+127.0.0.0/8", "+192.168.1.0/24" ]
    },
    {
      "name" : "display",
      "password" : "...",
      "rights" : [ "user", "variable-write" ]
    }
  ]
}
```

| Key | Description |
|-----|-------------|
| `name` | User name. Required. |
| `password` | MD5 of `name:password`, as hex (`echo -n "admin:secret" \| md5sum`). Required. |
| `rights` | An array of rights, or rights separated by `/` or `,`. See below. |
| `remotes` | Where the user may log in from: `"+192.168.1.0/24"` allows, `"-192.168.1.13"` refuses; IPv4 or IPv6, with or without a prefix length. A refusing entry that matches always wins; when there are allowing entries one of them must match. Empty or missing: from anywhere. |

Other keys of the file (`events`, `filter`, `mask`, `note`, ...) are for the server drivers and are not used here.

## Rights

Reading, writing and creating variables need rights of their own, each one more than the one before:

| Right | What the user may do |
|-------|----------------------|
| `variable-read` (or `user`) | List the variables, read them, get the MDF and have values sent on change or at an interval. |
| `variable-write` | Also write the writable (`"rw"`) variables. |
| `variable-create` | Also create variables and delete the ones that were created. |
| `admin` | Everything. |

The server drivers ignore rights they do not know, so these names can be added to a users file they share. A number (`"0x200"`) gives its bits: `variable-read` is 0x100, `variable-write` 0x200 and `variable-create` 0x400. A user with none of them can not log in here.

Variables of the configuration with `"access" : "r"` can not be written by anyone, and variables of the configuration can not be deleted.

## Logging in

* Websocket, JSON: `{ "cmd" : "login", "user" : "admin", "password" : "secret" }`.
* Websocket or text interface, text commands: `USER admin` and then `PASS secret`.
* Websocket, when connecting: HTTP basic auth (`Authorization: Basic ...`). A wrong user or password gives 401.

After three wrong passwords the connection is closed. Failed logins are logged with the address of the client. A user that may not log in from the client's address gets the same answer as a wrong password.

## Without users

Without `path-users`, clients do not log in and may read every variable and write the `"rw"` ones, but not create or delete variables. Then only the websocket `token` (if set) keeps others out, so the interfaces listen on 127.0.0.1 by default, and the driver logs a warning when they listen elsewhere.

Passwords and the token are sent as they are: use `wss://` and `tls://` when they cross a network.

[filename](./bottom-copyright.md ':include')
