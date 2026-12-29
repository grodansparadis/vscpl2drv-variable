# Text interface

The variables can also be used with text commands, one command a line, in the style of the VSCP tcp/ip interface. The commands work on a TCP port of their own and over the [websocket](./websocket.md) (a websocket message that does not start with `{` is taken as text commands).

```json
"tcp" : {
  "enable" : true,
  "url" : "tcp://127.0.0.1:8886",
  "tls" : {
    "certificate" : "/etc/vscp/certs/cert.pem",
    "key" : "/etc/vscp/certs/key.pem",
    "ca" : ""
  }
}
```

| Key | Description | Default |
|-----|-------------|---------|
| `enable` | Start the text interface. If it can not start (port in use, missing TLS files) the driver does not open. | `false` |
| `url` | Address and port to listen on. `tcp://` for plain, `tls://` for TLS. `tcp://0.0.0.0:8886` listens on all interfaces. | `tcp://127.0.0.1:8886` |
| `tls.certificate`, `tls.key` | PEM certificate and private key, required for `tls://`. | |
| `tls.ca` | If set, clients must have a certificate signed by this CA. | |

With a users file clients log in with `USER` and `PASS` first, see [Users and rights](./users.md). Without one, anyone who can reach the port can read all variables and write the `"rw"` ones.

```
$ telnet localhost 8886
+OK - VSCP variable driver text interface. Log in with USER and PASS. HELP lists the commands.
USER admin
+OK - Password please.
PASS secret
+OK - Logged in (create).
READ outdoor_temperature
12.5
+OK - Success.
```

## Commands

Commands are not case sensitive. A command that works answers with its data lines (if any) and then `+OK - Success.`; one that fails answers with one line `-OK - ` and what was wrong.

| Command | Right | Description |
|---------|-------|-------------|
| `USER name` | | Log in, then `PASS`. |
| `PASS password` | | The password of the user. |
| `READ name` | read | The value of the variable. |
| `CHANGE name` | read | When the value last changed: ISO 8601, UTC (`2026-12-29T10:15:39Z`), or `never` if it has not changed since the driver started. |
| `WRITE name,value` | write | Write a writable (`"rw"`) variable. |
| `AUTO name,CHANGE,ON` | read | Send the variable each time its value changes. |
| `AUTO name,CHANGE,OFF` | read | Stop sending it on change. |
| `AUTO name,TIMER,secs` | read | Send the variable every `secs` seconds (max 86400); `0` stops it. |
| `CREATE name,persistent[,type[,size]]` | create | Create a variable. `persistent` is `yes` or `no`, `type` one of the [types](./variables.md) (default `double`), `size` the bytes of a `string` (default 64). |
| `DELETE name` | create | Delete a variable that was created. |
| `LIST` | read | All variables, one a line: `name,type,access,persistent` (`outdoor,float,r,yes`). |
| `MDF` | read | The MDF of the driver. |
| `HELP` | | The commands. |
| `NOOP` | | Nothing (`+OK`). |
| `QUIT` | | Close the connection. |

`*` as the name of `AUTO` means all variables: `AUTO *,CHANGE,ON` also sends `CREATED name` and `DELETED name` when variables are created or deleted.

## Values

* Numbers as decimal text, `bool` as `true` or `false`, `date` as `2026-12-29` and `time` as `13:05:00` (empty when not set).
* Strings are quoted, with `\"`, `\\`, `\r`, `\n` and `\t` for those characters: `"Hello, \"world\""`.

`WRITE` takes the value after the first comma, so it may hold commas. A quoted value is unquoted the same way; a value that does not start with `"` is taken as it is (`WRITE label,Living room, east`).

## Sent by the driver

Variables sent on change or at an interval come as lines of their own, between the responses to commands:

```
AUTO name,CHANGE,value,time
AUTO name,TIMER,value,time
```

`time` is when the value last changed (ISO 8601, UTC; empty if it has not changed since the driver started). A client should take a line starting with `AUTO `, `CREATED ` or `DELETED ` as a sent value, not as part of the response to a command (values can not start with these words: strings are quoted).

Lines can be at most 8192 bytes; a longer line closes the connection. After three wrong passwords the connection is closed.

[filename](./bottom-copyright.md ':include')
