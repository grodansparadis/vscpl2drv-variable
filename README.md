# vscpl2drv-variable

<img src="./logo.png" width="100">

  * **Available for**: Linux, Windows, macOS
  * **Driver Linux**: libvscpl2drv-variable.so
  * **Driver Windows**: vscpl2drv-variable.dll
  * **Driver macOS**: libvscpl2drv-variable.dylib

A VSCP Level II driver that keeps VSCP measurements in **variables**. It brings back the variable functionality the VSCP daemon had before version 14.0.0, as a driver, and makes the variables readable by other nodes over the VSCP register protocol.

* A variable holds one value, the latest: `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float` or `double`. No history is kept.
* It is updated by VSCP events: measurements (filtered on class, type, GUID, sensor index, zone, subzone and unit, with optional scaling), or any event that sets a fixed value (ON → `true`).
* Aggregate variables hold the **mean, median, standard deviation, sum, min, max or count** of another variable over a period (`"15m"`, `"1h"`, `"1d"` ...). The result is written to the variable when the period is done. Aggregates of aggregates work too (the daily max of hourly means).
* **Persistent** variables are saved when the driver closes (and at an optional interval) and restored when it starts.
* The variables are laid out in the driver's **Level II register space** (MSB first), together with the **VSCP standard registers**. Other nodes read them, and write the writable ones, with the standard Level II register read/write events, just as from any other Level II node.
* An **in-memory MDF** describes every variable and its location (as registers and remote variables). Get it with the *get embedded MDF* event, or have it written to a file.
* The node answers *who is there*, *get event interest* and *get decision matrix info*, and sends a Level II heartbeat.
* An optional **websocket interface** (`ws://` or `wss://`, with an optional token) lets a web page or a script list the variables, fetch a value, write the writable ones and subscribe to get updates pushed as they happen, with JSON messages: `{ "cmd" : "get", "name" : "outdoor_temperature" }`, `{ "cmd" : "set", "name" : "setpoint", "value" : 22 }`, `{ "cmd" : "subscribe", "names" : [ "outdoor_temperature" ] }`.

## Example

```json
{
  "persistence-path" : "/var/lib/vscp/vscpl2drv-variable/variables.json",
  "variables" : [
    { "name" : "outdoor_temperature", "type" : "float", "persistent" : true,
      "source" : { "class" : 10, "type" : 6, "sensor-index" : 0 } },
    { "name" : "outdoor_temperature_hour_mean", "type" : "float",
      "aggregate" : { "variable" : "outdoor_temperature", "function" : "mean", "period" : "1h" } },
    { "name" : "setpoint", "type" : "int16_t", "access" : "rw", "persistent" : true, "default" : 21 }
  ]
}
```

`outdoor_temperature` is then at registers 0x00-0x03, `outdoor_temperature_hour_mean` at 0x04-0x07 and `setpoint` at 0x08-0x09.

A complete sample is in [resources/linux/variable.json](resources/linux/variable.json). All options, the register map and the events the driver answers are described in the man page, [man/vscpl2drv-variable.1.md](man/vscpl2drv-variable.1.md).

## Build

```bash
sudo apt install build-essential cmake libssl-dev libexpat1-dev pandoc
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DVSCPL2DRV_VARIABLE_BUILD_TESTS=ON
cmake --build build
(cd build && ctest --output-on-failure)
sudo cmake --install build
```

The VSCP sources, spdlog, nlohmann/json and mongoose (websocket server) are fetched by CMake.

## Other sources of information

 * The VSCP site - https://www.vscp.org
 * The VSCP register model and remote variables - https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_register_abstraction_model
 * VSCP discussions - https://github.com/grodansparadis/vscp/discussions

## License

The driver code is released under the [MIT license](./LICENSE).
