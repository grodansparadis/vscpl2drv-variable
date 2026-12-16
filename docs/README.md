# vscpl2drv-variable

![VSCP logo](./images/logo_100.png)

* **Available for**: Linux (also the Raspberry Pi, 32-bit and 64-bit), Windows and macOS
* **Driver**: libvscpl2drv-variable.so (Linux), vscpl2drv-variable.dll (Windows), libvscpl2drv-variable.dylib (macOS)
* **Document version**: ${/var/document-version} (${/var/creation-time})

## Introduction

vscpl2drv-variable is a VSCP Level II driver that keeps values in **variables** and is a **Level II node** of its own. It brings back the variables the VSCP daemon had before version 14.0.0, as a driver, in a form every VSCP tool can read.

* A variable holds one value, the latest, as a remote variable type: `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float` or `double`.
* It is updated by events: any measurement (filtered on class, type, GUID, sensor index, zone, subzone and unit, with scaling), or any event that sets a fixed value (ON sets `true`). All measurement classes and codings are read.
* **Aggregate** variables hold the mean, median, standard deviation, sum, minimum, maximum or count of another variable over a period (`"15m"`, `"1h"`, `"1d"`).
* The variables are the **registers** of the node: other nodes and VSCP Works read them, and write the writable ones, with the standard Level II register events, as from any Level II node. An **MDF** that describes each variable as a register and a remote variable is made from the configuration and sent on request.
* **Persistent** variables are saved to disk at an interval and when the driver stops, and restored when it starts.
* A variable can be **reported** as a measurement event of this node, at an interval or when it changes, with the class, type, sensor index, unit and coding you choose: as if a sensor of the node measured it.
* An optional **websocket** interface (`ws://` or `wss://`, with a token and optionally client certificates) lets a web page or a script list, get and set variables and subscribe to their updates.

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

`outdoor_temperature` is then registers 0x00-0x03, `outdoor_temperature_hour_mean` 0x04-0x07 (and is sent as a temperature from sensor 1 each hour) and `setpoint` 0x08-0x09, which other nodes can write.

## Contents

* [Install the driver](./install.md)
* [Build the driver from source](./build.md)
* [Configure the driver](./configure.md)
* [Variables](./variables.md)
* [Reports](./reports.md)
* [The node: registers and MDF](./node.md)
* [Websocket interface](./websocket.md)
* [FAQ](./faq.md)
* [Useful links](./links.md)
* [Document History](./history.md)

[filename](./bottom-copyright.md ':include')
