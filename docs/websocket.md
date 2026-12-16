# Websocket interface

```json
"websocket" : {
  "enable" : true,
  "url" : "ws://127.0.0.1:8885",
  "path" : "/variables",
  "token" : "a long random secret",
  "tls" : {
    "certificate" : "/etc/vscp/certs/cert.pem",
    "key" : "/etc/vscp/certs/key.pem",
    "ca" : ""
  }
}
```

| Key | Description | Default |
|-----|-------------|---------|
| `enable` | Start the websocket interface. If it can not start (port in use, missing TLS files) the driver does not open. | `false` |
| `url` | Address and port to listen on. `ws://` for plain, `wss://` for TLS. `ws://0.0.0.0:8885` listens on all interfaces. | `ws://127.0.0.1:8885` |
| `path` | Path clients connect to; other paths get 404. | `/variables` |
| `token` | If set, clients must send it, as `Authorization: Bearer <token>` or, for web browsers that can not set headers, as `?token=<token>` in the URL. Wrong or missing token: 401. Max 255 characters. | none |
| `tls.certificate`, `tls.key` | PEM certificate and private key, required for `wss://`. | |
| `tls.ca` | If set, clients must have a certificate signed by this CA (two-way TLS): a client without one is refused. | |

Without a token anyone who can reach the port can read all variables and write the `"rw"` ones, so the default only listens on 127.0.0.1, and the driver logs a warning when it listens elsewhere without a token. A token sent in the URL can end up in proxy and browser logs; use `wss://` when it crosses a network.

Clients send one JSON object per text message and get one JSON object back. `id` is optional and is returned in the response.

| Request | Response |
|---------|----------|
| `{ "id" : 1, "cmd" : "list" }` | `{ "id" : 1, "ok" : true, "variables" : [ ... ] }` |
| `{ "id" : 2, "cmd" : "get", "name" : "outdoor_temperature" }` | `{ "id" : 2, "ok" : true, "variable" : { ... } }` |
| `{ "id" : 3, "cmd" : "set", "name" : "setpoint", "value" : 22 }` | `{ "id" : 3, "ok" : true, "variable" : { ... } }` with the new value |
| `{ "id" : 4, "cmd" : "mdf" }` | `{ "id" : 4, "ok" : true, "mdf" : "<?xml ..." }` |
| `{ "id" : 5, "cmd" : "subscribe", "names" : [ "outdoor_temperature" ], "mode" : "change" }` | `{ "id" : 5, "ok" : true, "subscribed" : [ ... ], "mode" : "change", "variables" : [ ... ] }` |
| `{ "id" : 6, "cmd" : "unsubscribe", "names" : [ "outdoor_temperature" ] }` | `{ "id" : 6, "ok" : true, "subscribed" : [ ... ], "mode" : "change" }` |

A variable is described as:

```json
{
  "name" : "setpoint",
  "type" : "int16_t",
  "value" : 22,
  "access" : "rw",
  "persistent" : true,
  "offset" : 4,
  "updates" : 3,
  "updated" : 1796162432,
  "unit" : "°C",
  "description" : "Set point",
  "aggregate" : { "variable" : "...", "function" : "mean", "period" : 3600 }
}
```

`updated` is the UTC time (seconds) of the last update, `null` if the variable has not been updated since the driver started; `updates` is the number of updates since then. `unit`, `description` and `aggregate` are only there when they are set. `value` is `true`/`false` for a `bool`, an exact integer for the integer types and a number for `float` and `double` (`null` for NaN or infinity).

Only variables with `"access" : "rw"` can be set; anything else gives `"ok" : false` and an `error` text (also for an unknown variable, a missing name or a value that is not valid for the type). `value` takes the same forms as `default` in the configuration and is converted to the type the same way. A set is an update like any other: aggregates of the variable get the value as a sample, and a persistent variable is saved with it.

## Subscriptions

A client that subscribes gets a message pushed to it each time one of its variables is updated, whatever made the update: a VSCP event, a register write, another websocket client, the end of an aggregation period or a node reset.

```json
{ "event" : "update", "changed" : true, "variable" : { "name" : "outdoor_temperature", "value" : 12.5, ... } }
```

Pushed messages have `event` and no `ok`, so a client can tell them from responses. `variable` is described as for `get`.

* `subscribe` with `names` (an array) or `name` adds those variables to the subscription of the client. Without them the client subscribes to all variables. An unknown name fails the whole request and changes nothing. Subscribing adds to what the client already has.
* `mode` is `"change"` (default): only updates that change the value are pushed; or `"update"`: every update is pushed, also when the value is the same (a sensor that reports the same temperature again). The mode is for the whole subscription of the client.
* The response lists the subscription (`"*"` for all variables) and has the current state of the variables subscribed to, so the client needs no `get` first.
* `unsubscribe` with names removes those; without names it ends the subscription. A client subscribed to all variables can only unsubscribe all.

Subscriptions belong to the connection and end when it closes. Updates are pushed as they happen. If clients can not keep up, the oldest of the waiting updates are dropped (more than 10000 waiting) and a client with more than 4 MB of unsent data misses updates until it has caught up; a warning is logged when updates are dropped. A client that must not miss a value should `get` it again after reconnecting.

[filename](./bottom-copyright.md ':include')
