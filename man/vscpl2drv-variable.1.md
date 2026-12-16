% VSCPL2DRV-VARIABLE(1) VSCP Level II driver
% Åke Hedman, Grodans Paradis AB
% December 2026

# NAME

vscpl2drv-variable - VSCP Level II driver that keeps measurements in typed variables

# SYNOPSIS

**libvscpl2drv-variable.so** (Linux), **vscpl2drv-variable.dll** (Windows), **libvscpl2drv-variable.dylib** (macOS)

A VSCP Level II driver. It is loaded by the VSCP daemon (**vscpd**(8)) or any other program that uses the VSCP Level II driver API, and is configured with the JSON configuration file described below.

# DESCRIPTION

The driver keeps a set of **variables**. Each variable holds one value, the latest one; no history is kept.

* A variable has a type: `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float` (32-bit) or `double` (64-bit).
* A variable is updated by VSCP events (**source**): a measurement event sets it to the measured value, any other event can set it to a fixed value (an ON event sets a `bool` to `true`, for example).
* A variable can instead be an **aggregate** of another variable: the mean, median, standard deviation, sum, minimum, maximum or number of the values the other variable got during a period (a minute, an hour, a day ...). When the period is done the result is written to the aggregate variable and a new period starts.
* A variable can be **persistent**: its value is saved when the driver is closed (and, if set, at an interval) and restored when it starts.
* All variables are laid out in the **Level II register space** of the node the driver implements, so other nodes read them, and write the writable ones, with the standard Level II register read/write events, just as from any other Level II node. The VSCP **standard registers** are there too.
* The node has an **in-memory MDF** that describes all variables (as registers and remote variables) and where they are located. Get it with the *get embedded MDF* event, or have the driver write it to a file.
* A variable can be **reported**: sent as a measurement event of this node, at an interval or when it changes, with the class, type, sensor index, unit and coding set in the configuration.
* An optional **websocket interface** lets other programs (a web page, a script) list the variables, fetch a value, write the writable ones and subscribe to have updates pushed to them, with JSON messages.

# CONFIGURATION

The driver is configured with a JSON file (or a JSON string handed to the driver as the configuration path). A sample configuration file is in `resources/linux/variable.json` of the repository and is installed to */usr/share/vscpl2drv-variable/* by the Linux packages.

## Adding the driver to the VSCP daemon

```json
"drivers" : {
  "level2" : [
    {
      "enable" : true,
      "name" : "variables",
      "path-driver" : "/var/lib/vscp/drivers/level2/libvscpl2drv-variable.so",
      "path-config" : "/etc/vscp/variable.json",
      "guid" : "FF:FF:FF:FF:FF:FF:FF:F5:00:00:00:00:00:00:00:00"
    }
  ]
}
```

The **guid** is the GUID of the node the driver implements. Register read and write requests are addressed to it, and the events the driver sends have it.

## Driver configuration file

```json
{
  "debug" : false,
  "max-queue-size" : 32000,
  "name" : "variables",
  "persistence-path" : "/var/lib/vscp/vscpl2drv-variable/variables.json",
  "save-interval" : 600,
  "heartbeat-interval" : 60,
  "mdf-url" : "",
  "mdf-path" : "",
  "manufacturer-id" : 0,
  "sub-device-id" : 0,
  "register-base" : 0,
  "websocket" : { ... },
  "variables" : [ ... ],
  "logging" : { ... }
}
```

| Option | Description | Default |
|--------|-------------|---------|
| `debug` | Extra debug output (every event from the host is logged). | `false` |
| `max-queue-size` | Max number of events in the send and receive queues. | `32000` |
| `name` | Name of the node, max 64 bytes. Sent in the heartbeat and used as the MDF module name. | `vscpl2drv-variable` |
| `persistence-path` | File persistent variables (and the user id registers) are saved to. Empty: nothing is saved. | `/var/lib/vscp/vscpl2drv-variable/variables.json` |
| `save-interval` | Also save persistent variables this often (seconds), so less is lost if the host dies. `0`: only when the driver is closed. | `0` |
| `heartbeat-interval` | Send a Level II heartbeat (CLASS2.INFORMATION, Type=2) this often (seconds). `0`: never. | `60` |
| `mdf-url` | MDF URL in the standard registers 0xE0-0xFF, max 32 characters. Empty means the MDF is embedded. | empty |
| `mdf-path` | If set, the generated MDF is also written to this file when the driver starts. | empty |
| `manufacturer-id` | Manufacturer device id (standard registers 0x89-0x8C). | `0` |
| `sub-device-id` | Manufacturer sub device id (standard registers 0x8D-0x90). | `0` |
| `register-base` | Register address of the first variable that has no `offset`. A number or a string (`"0x1000"`). | `0` |
| `variables` | The variables, see below. | none |
| `websocket` | The optional websocket interface, see *Websocket interface*. | off |

The `logging` block is the same as for other VSCP Level II drivers (`console-enable-log`, `console-log-level`, `console-pattern`, `file-enable-log`, `file-log-level`, `file-pattern`, `file-path`, `file-max-size`, `file-max-files`).

## Variables

```json
{
  "name" : "outdoor_temperature",
  "type" : "float",
  "access" : "r",
  "persistent" : true,
  "default" : 0,
  "offset" : "0x10",
  "unit" : "°C",
  "description" : "Outdoor temperature",
  "source" : { "class" : 10, "type" : 6, "sensor-index" : 0 }
}
```

| Key | Description | Default |
|-----|-------------|---------|
| `name` | Unique name, 1-64 characters: letters, digits, `_`, `-` and `.`. Required. | |
| `type` | `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float` or `double`. The synonyms of the VSCP specification (`byte`, `char`, `short`, `integer`, `long`, `ulong`) also work. Required. | |
| `access` | `"r"`: other nodes can only read the variable. `"rw"`: they can also write it with register writes. Aggregate variables are always read only. | `"r"` |
| `persistent` | `true`: the value is saved and restored when the driver restarts. | `false` |
| `default` | Value at start (if not restored) and after a node reset. A number, `true`/`false`, or a string with a number (`"0x1F"`). | `0` |
| `offset` | Register address of the variable (its most significant byte). Without it the variable is placed right after the previous one (starting at `register-base`). | |
| `unit`, `description` | Free text for the MDF. | |
| `source` | Event(s) that update the variable: one object or an array of objects (the first one that matches is used). | |
| `aggregate` | Makes this an aggregate of another variable (see below). A variable has `source` or `aggregate`, not both. | |

A variable with neither `source` nor `aggregate` is only changed by register writes (with `"access" : "rw"`).

Values are converted to the type of the variable: integers are rounded to nearest and limited to the range of the type, `bool` is `true` for anything but zero.

### Source

| Key | Description |
|-----|-------------|
| `class` | VSCP class. Required. |
| `type` | VSCP type. Without it all types of the class match. |
| `guid` | GUID of the sender, 16 hex bytes separated by `:`; `*` for a byte that can be anything (`"FF:FF:FF:FF:FF:FF:FF:FE:*:*:*:*:*:*:*:*"`). Without it events from all senders match. |
| `sensor-index`, `zone`, `subzone` | Must be equal to those of the event. For measurements they are taken from the measurement; for other events from data bytes 0, 1 and 2 (index, zone, subzone, after the GUID of CLASS2.LEVEL1 events), as most VSCP events have them. |
| `unit` | Measurement unit (0-3 for Level I). Only measurements match. |
| `value` | Set the variable to this value when the event comes. Without it the event must be a measurement and its value is used. |
| `factor`, `offset` | The variable gets `measurement * factor + offset`. Default 1 and 0. |

Measurements are read from CLASS1.MEASUREMENT, CLASS1.DATA, CLASS1.MEASUREZONE, CLASS1.SETVALUEZONE, CLASS1.MEASUREMENT64, CLASS1.MEASUREMENT32, their CLASS2.LEVEL1 forms, CLASS2.MEASUREMENT_STR and CLASS2.MEASUREMENT_FLOAT.

### Aggregate

```json
"aggregate" : { "variable" : "outdoor_temperature", "function" : "mean", "period" : "1h" }
```

| Key | Description |
|-----|-------------|
| `variable` | Name of the variable whose values are aggregated. It can be another aggregate (for example the daily max of the hourly means). |
| `function` | `mean`, `median`, `stddev` (sample standard deviation, 0 for one value), `sum`, `min`, `max` or `count` (number of values). |
| `period` | Length of the period: seconds, or a string `"30s"`, `"15m"`, `"1h"`, `"1d"`. |

Every value the source variable gets during the period is used, also when it is the same as before. Periods are aligned to UTC: a `"1h"` period runs from the start of an hour to the start of the next, a `"1d"` period from 00:00 to 00:00 UTC. When a period is done the result is written to the aggregate variable; a period without values leaves the variable as it was. The values of the running period are kept in memory only (only the median keeps the values themselves; the others keep running sums) and are lost if the driver is stopped.

### Report

```json
"report" : { "class" : 10, "type" : 6, "sensor-index" : 1, "unit" : 1, "coding" : "normalized", "decimals" : 1, "interval" : "1h", "on-change" : false }
```

Sends the variable as a measurement event from the driver's GUID. `class`: 10-14, 15, 60-64, 65-69, 70-74, 85-89, 1040 or 1060 (default 10). `type`: the event's type (required). `sensor-index`, `unit`, `index`, `zone`, `subzone`: the event's. `coding` (`float`, `normalized`, `integer`, `string`) and `decimals` for the coded classes. `interval`: send this often; `on-change`: send when the value changes, at most each `min-interval`; one of them is needed. `max-age`: do not send a value older than this. `priority`: 0-7 (default 3).

## Register space

Each variable is stored in register space **most significant byte first**, as the VSCP specification stores remote variables, in as many registers as its type takes (`bool` and 8-bit types 1, 16-bit 2, 32-bit and `float` 4, 64-bit and `double` 8). `float` and `double` are IEEE-754. A `bool` is 0 or 1. Registers without a variable read as 0. The register space is not paged (page 0).

Write all bytes of a multi byte variable in one write event. The variable gets its new value when the whole write is done.

The standard registers:

| Address | Description |
|---------|-------------|
| 0xFFFF0000-0xFFFF0001 | Max frame size, 512 (read only). |
| 0xFFFFFF80 | Alarm status, always 0. |
| 0xFFFFFF81-0xFFFFFF82 | VSCP major/minor version. |
| 0xFFFFFF83 | Error counter (writable). |
| 0xFFFFFF84-0xFFFFFF88 | User id (writable, persistent). |
| 0xFFFFFF89-0xFFFFFF90 | Manufacturer device id and sub device id. |
| 0xFFFFFF91 | Nickname, 0xFF (a Level II node has none). |
| 0xFFFFFF92-0xFFFFFF93 | Page select (writable, not used). |
| 0xFFFFFF94-0xFFFFFF96 | Firmware version: year (two digits), month, patch of the driver version. |
| 0xFFFFFF97 | Boot loader, 0xFF (none). |
| 0xFFFFFFA2 | Node reset: write 0x55 and then 0xAA within one second to set all variables to their defaults (and clear the user id, error counter and running aggregation periods). |
| 0xFFFFFFD0-0xFFFFFFDF | GUID. |
| 0xFFFFFFE0-0xFFFFFFFF | MDF URL (`mdf-url`), zeros when the MDF is embedded. |

## Events the driver answers

| Request | Response |
|---------|----------|
| CLASS2.PROTOCOL, Type=1, read register (GUID of the node) | CLASS2.PROTOCOL, Type=3 |
| CLASS2.PROTOCOL, Type=2, write register (GUID of the node) | CLASS2.PROTOCOL, Type=3 with the registers read back |
| CLASS2.PROTOCOL, Type=43/44, read/write register direct | CLASS2.PROTOCOL, Type=3 |
| CLASS1.PROTOCOL, Type=31, who is there (all nodes or the GUID of the node) | CLASS2.PROTOCOL, Type=32 |
| CLASS1.PROTOCOL, Type=33, get decision matrix info | CLASS2.PROTOCOL, Type=34, no decision matrix |
| CLASS1.PROTOCOL, Type=35, get embedded MDF | CLASS2.PROTOCOL, Type=36, the MDF in frames of 508 bytes |
| CLASS1.PROTOCOL, Type=40, get event interest | CLASS2.PROTOCOL, Type=41, the classes/types of the sources and the protocol classes |

The CLASS1.PROTOCOL requests other than *who is there* must carry the GUID of the node: as CLASS2.LEVEL1.PROTOCOL (GUID in the first 16 data bytes), or as CLASS1.PROTOCOL with the GUID as data. A read returns at most 508 registers.

## MDF

The MDF is generated from the configuration. It is a Level 2 MDF with a register entry (`type="block"` with a `span` for multi byte variables) and a remote variable (`<remotevar>`, with type, default, offset and access) for each variable. The standard registers are not listed. Get it with the *get embedded MDF* request or set `mdf-path` to have it written to a file when the driver starts.

## Websocket interface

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

### Subscriptions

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

## Persistence file

```json
{
  "version" : 1,
  "saved" : 1796083200,
  "user-id" : [ 0, 0, 0, 0, 0 ],
  "variables" : {
    "outdoor_temperature" : { "type" : "float", "value" : -3.5 }
  }
}
```

The file is written to a temporary file first and then renamed. Values of variables that are no longer persistent, or no longer configured, are ignored when the file is read; a value of another type is converted.

# FILES

*/var/lib/vscp/drivers/level2/libvscpl2drv-variable.so*
:   The driver (Linux).

*/var/lib/vscp/vscpl2drv-variable/variables.json*
:   Default persistence file.

*/usr/share/vscpl2drv-variable/variable.json*
:   Sample configuration.

# SEE ALSO

**vscpd**(8), **vscpl2drv-table**(1). The manual: https://grodansparadis.github.io/vscpl2drv-variable/

The source code: <https://github.com/grodansparadis/vscpl2drv-variable>

The VSCP specification (register model and remote variables): <https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_register_abstraction_model>

# COPYRIGHT

Copyright 2000-2026 Åke Hedman, Grodans Paradis AB. See the LICENSE file of the driver.
