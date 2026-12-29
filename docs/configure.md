# Configure the driver

## Adding the driver to the VSCP daemon

Add the driver to the level II driver section of the VSCP daemon configuration file (default */etc/vscp/vscpd.json*):

```json
"drivers" : {
  "level2" : [
    {
      "enable" : true,
      "name" : "variables",
      "path-driver" : "/var/lib/vscp/drivers/level2/libvscpl2drv-variable.so",
      "path-config" : "/etc/vscp/variable.json",
      "guid" : "FF:FF:FF:FF:FF:FF:FF:FC:88:99:AA:BB:CC:DD:EE:05"
    }
  ]
}
```

| Option | Description |
|--------|-------------|
| `enable` | The driver is loaded if `true`. |
| `name` | A name of your choice for the driver instance. |
| `path-driver` | Path to the driver. |
| `path-config` | Path to the driver configuration file (described below). The JSON itself can also be given here. |
| `guid` | GUID of the driver instance: the GUID of the node. Register reads and writes are sent to it, and its events carry it. |

Several instances can run at once, each with its own configuration, GUID and persistence file: each is a node of its own.

## The configuration file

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
  "path-users" : "/etc/vscp/users.json",
  "websocket" : { ... },
  "tcp" : { ... },
  "variables" : [ ... ],
  "logging" : { ... }
}
```

| Option | Description | Default |
|--------|-------------|---------|
| `debug` | Extra debug output (every event from the host is logged). | `false` |
| `max-queue-size` | Max number of events waiting for the driver, and for the host. More are dropped, with a warning in the log. | `32000` |
| `name` | Name of the node, max 64 bytes. Sent in the heartbeat and used as the MDF module name. | `vscpl2drv-variable` |
| `persistence-path` | File persistent variables (and the user id registers) are saved to; its folder is made if needed. Empty: nothing is saved. | see below |
| `save-interval` | Also save persistent variables this often (seconds, or a time like `"10m"`), so less is lost if the computer stops. `0`: only when the driver is closed. | `0` |
| `heartbeat-interval` | Send a Level II heartbeat (CLASS2.INFORMATION, Type=2) this often (seconds, or a time like `"1m"`). `0`: never. | `60` |
| `mdf-url` | MDF URL in the standard registers 0xE0-0xFF, max 32 characters. Empty means the MDF is embedded. | empty |
| `mdf-path` | If set, the generated MDF is also written to this file when the driver starts. | empty |
| `manufacturer-id` | Manufacturer device id (standard registers 0x89-0x8C). | `0` |
| `sub-device-id` | Manufacturer sub device id (standard registers 0x8D-0x90). | `0` |
| `register-base` | Register address of the first variable that has no `offset`. A number or a string (`"0x1000"`). | `0` |
| `variables` | The variables, see below. | none |
| `path-users` | Users file of the websocket and text interfaces, in the format of the VSCP server drivers (the same file can be used). With users, clients must log in, and what they may do is set by the user's rights, see [Users and rights](./users.md). Empty: no login. | empty |
| `websocket` | The optional websocket interface, see [Websocket interface](./websocket.md). | off |
| `tcp` | The optional text interface on a TCP port, see [Text interface](./text.md). | off |

The default `persistence-path` is */var/lib/vscp/vscpl2drv-variable/variables.json* on Linux, */usr/local/var/lib/vscp/vscpl2drv-variable/variables.json* on macOS and *C:/ProgramData/vscp/vscpl2drv-variable/variables.json* on Windows.

The driver refuses to start if a setting is wrong, and writes what is wrong to the log.

### Logging

| Option | Description |
|--------|-------------|
| `console-enable-log` | Log to the console (standard output). |
| `console-log-level` | `off`, `critical`, `error`, `warn`, `info`, `debug` or `trace`. |
| `console-pattern` | [spdlog pattern](https://github.com/gabime/spdlog/wiki/3.-Custom-formatting) of the console lines. |
| `file-enable-log` | Log to a file. |
| `file-log-level` | Level of the file log. |
| `file-pattern` | Pattern of the file lines. |
| `file-path` | The log file. Its folder must exist. |
| `file-max-size` | Bytes in a log file before a new one is started. |
| `file-max-files` | Log files kept. |

At level `trace` each report sent is logged.

## The persistence file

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

[filename](./bottom-copyright.md ':include')
