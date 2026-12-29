# vscpl2drv-variable

![License](https://img.shields.io/badge/license-MIT-blue.svg)
[![Linux](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-linux.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-linux.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi arm64](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-raspberry-pi-arm64.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-raspberry-pi-arm64.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi armhf](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-raspberry-pi-armhf.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-raspberry-pi-armhf.yml?query=branch%3Amaster+is%3Asuccess)
[![Windows](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-windows.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-windows.yml?query=branch%3Amaster+is%3Asuccess)
[![macOS](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-macos.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/build-macos.yml?query=branch%3Amaster+is%3Asuccess)
[![PDF manual](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/docs-pdf.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-variable/actions/workflows/docs-pdf.yml?query=branch%3Amaster+is%3Asuccess)
[![Project Status: Active](https://www.repostatus.org/badges/latest/active.svg)](https://www.repostatus.org/#active)


<img src="./logo.png" width="100">

**Documentation:** <https://grodansparadis.github.io/vscpl2drv-variable/>

  * **Available for**: Linux (also the Raspberry Pi, 32-bit and 64-bit), Windows and macOS
  * **Driver**: libvscpl2drv-variable.so (Linux), vscpl2drv-variable.dll (Windows), libvscpl2drv-variable.dylib (macOS)

A VSCP Level II driver that keeps VSCP measurements in **variables**. It brings back the variable functionality the VSCP daemon had before version 14.0.0, as a driver, and makes the variables readable by other nodes over the VSCP register protocol.

* A variable holds one value, the latest: `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float` or `double`. No history is kept.
* It is updated by VSCP events: measurements of any class and coding (filtered on class, type, GUID, sensor index, zone, subzone and unit, with optional scaling), or any event that sets a fixed value (ON → `true`).
* Aggregate variables hold the **mean, median, standard deviation, sum, min, max or count** of another variable over a period (`"15m"`, `"1h"`, `"1d"` ...). The result is written to the variable when the period is done. Aggregates of aggregates work too (the daily max of hourly means).
* **Persistent** variables are saved when the driver closes (and at an optional interval) and restored when it starts.
* The variables are laid out in the driver's **Level II register space** (MSB first), together with the **VSCP standard registers**. Other nodes read them, and write the writable ones, with the standard Level II register read/write events, just as from any other Level II node.
* An **in-memory MDF** describes every variable and its location (as registers and remote variables). Get it with the *get embedded MDF* event, or have it written to a file.
* A variable can be **reported** as a measurement event of this node, at an interval or when it changes, with the class, type, sensor index, unit and coding you choose: as if a sensor of the node measured it.
* The node answers *who is there*, *get event interest* and *get decision matrix info*, and sends a Level II heartbeat.
* An optional **websocket interface** (`ws://` or `wss://`, with an optional token) lets a web page or a script list the variables, fetch a value, write the writable ones and subscribe to get updates pushed as they happen, with JSON messages: `{ "cmd" : "get", "name" : "outdoor_temperature" }`, `{ "cmd" : "set", "name" : "setpoint", "value" : 22 }`, `{ "cmd" : "subscribe", "names" : [ "outdoor_temperature" ] }`.
* A **text interface** on a TCP port (`tcp://` or `tls://`) and over the websocket, with commands in the style of the VSCP tcp/ip interface: `READ name`, `CHANGE name` (when it last changed), `WRITE name,value`, `AUTO name,CHANGE,ON` (send on change), `AUTO name,TIMER,10` (send every 10 s), `CREATE name,yes,string,32` and `DELETE name`.
* **Users**: clients log in as users of the daemon's users file (the format of the VSCP server drivers), and rights decide who may read, write, and create or delete variables.
* Variables can be `bool`, 8 to 64-bit integers, `float`, `double`, `string`, `date` or `time`, the remote variable types of the MDF. Clients can create variables, persistent or not, while the driver runs.

## Example

```json
{
  "persistence-path" : "/var/lib/vscp/vscpl2drv-variable/variables.json",
  "variables" : [
    { "name" : "outdoor_temperature", "type" : "float", "persistent" : true,
      "source" : { "class" : 10, "type" : 6, "sensor-index" : 0 } },
    { "name" : "outdoor_temperature_hour_mean", "type" : "float",
      "aggregate" : { "variable" : "outdoor_temperature", "function" : "mean", "period" : "1h" },
      "report" : { "class" : 10, "type" : 6, "sensor-index" : 1, "unit" : 1, "interval" : "1h" } },
    { "name" : "setpoint", "type" : "int16_t", "access" : "rw", "persistent" : true, "default" : 21 }
  ]
}
```

`outdoor_temperature` is then at registers 0x00-0x03, `outdoor_temperature_hour_mean` at 0x04-0x07 (sent as a temperature from sensor 1 each hour) and `setpoint` at 0x08-0x09.

A complete sample is in [resources/linux/variable.json](resources/linux/variable.json).

## Documentation

The manual is at <https://grodansparadis.github.io/vscpl2drv-variable> and [as a PDF](https://github.com/grodansparadis/vscpl2drv-variable/releases/download/docs-latest/vscpl2drv-variable.pdf). The sources are in the [docs](./docs) folder.

## Install

Download the package for your system from the [releases](https://github.com/grodansparadis/vscpl2drv-variable/releases): Debian packages for 64-bit and 32-bit Raspberry Pi OS (arm64, armhf) and PCs (amd64), a ZIP for Windows and a tar.gz for macOS. On Debian, Ubuntu and Raspberry Pi OS:

```bash
sudo apt install ./vscpl2drv-variable_x.y.z_arm64.deb
```

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build
```

CMake fetches everything that is needed (mongoose, spdlog, nlohmann/json and the VSCP headers): no OpenSSL or other library. See [docs/build.md](./docs/build.md) for Windows, macOS and cross-compiling for the Raspberry Pi.

## Other sources of information

 * The VSCP site - https://www.vscp.org
 * The VSCP register model and remote variables - https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_register_abstraction_model
 * VSCP discussions - https://github.com/grodansparadis/vscp/discussions

## License

The driver code is released under the [MIT license](./LICENSE). The documentation is licensed under Creative Commons BY 4.0.
