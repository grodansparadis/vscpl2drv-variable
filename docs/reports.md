# Reports

A variable can be sent as a measurement event, as if a sensor of this node measured it: at an interval, when it changes, or both. The event comes from the driver's GUID, so other nodes, the decision matrix of the daemon or VSCP Works see the driver as a node that measures.

Use it to

* send the hourly mean of a temperature as a temperature event each hour,
* pass on a value with another class or coding: a CLASS1.MEASUREMENT from an old node as a CLASS2.MEASUREMENT_FLOAT,
* repeat a value that comes seldom, for a display that wants it each minute,
* tell other nodes when a set point that is written to the registers or over the websocket changes.

```json
{
  "name" : "outdoor_temperature_hour_mean",
  "type" : "float",
  "aggregate" : { "variable" : "outdoor_temperature", "function" : "mean", "period" : "1h" },
  "report" : {
    "class" : 10, "type" : 6, "sensor-index" : 1, "unit" : 1,
    "coding" : "normalized", "decimals" : 1,
    "interval" : "1h"
  }
}
```

| Key | Description | Default |
|-----|-------------|---------|
| `class` | The measurement class of the event, see below. | `10` |
| `type` | The event's type: the measurement type (6 is temperature). With an X1-X4 class, the type in that class (0-255). Required. | |
| `sensor-index` | The sensor index: 0-7 for Level I classes, 0-255 for 1040 and 1060. | `0` |
| `unit` | The unit: 0-3 for Level I classes (for a temperature 0 is kelvin, 1 °C, 2 °F), 0-255 for 1040 and 1060. | `0` |
| `index`, `zone`, `subzone` | For the zone classes (65-69, 85-89); `zone` and `subzone` also for 1040 and 1060. | `0` |
| `coding` | For the classes with a data coding byte: `float`, `normalized`, `integer` or `string`. | `float` |
| `decimals` | Decimals of `normalized` and `string` values (0-7). | `2` |
| `interval` | Send the value this often: seconds or a time like `"30s"`, `"5m"`, `"1h"`. | none |
| `on-change` | Send the value when it changes. | `false` |
| `min-interval` | With `on-change`: at most one event each this long. A change in between is sent when the time has passed (the newest value). | `0` |
| `max-age` | Do not send the value if the variable has not been updated for this long (a sensor that is gone). Also nothing is sent before the first update. Whole seconds. | always sent |
| `priority` | The event's priority, 0 (highest) - 7. | `3` |

An `interval` or `on-change` is needed (or both: a change is sent at once, and the value is also sent each interval). The first timed report comes one interval after the driver starts; then they keep the same beat. A `bool` is sent as 0 or 1.

## The classes

| Class | The event's data |
|-------|------------------|
| 10 CLASS1.MEASUREMENT, 11-14 X1-X4, 15 CLASS1.DATA | The coding byte (coding, unit, sensor index) and the value, at most 7 bytes. |
| 60 CLASS1.MEASUREMENT64, 61-64 | The value as a double (8 bytes). No sensor index or unit. |
| 70 CLASS1.MEASUREMENT32, 71-74 | The value as a float (4 bytes). No sensor index or unit. |
| 65 CLASS1.MEASUREZONE, 66-69, 85 CLASS1.SETVALUEZONE, 86-89 | Index, zone, subzone, the coding byte and the value, at most 4 bytes. |
| 1040 CLASS2.MEASUREMENT_STR | Sensor index, zone, subzone, unit and the value as text with `decimals`. |
| 1060 CLASS2.MEASUREMENT_FLOAT | Sensor index, zone, subzone, unit and the value as a double. |

## The codings

| `coding` | The value | Example: 21.456, `"decimals" : 2` |
|----------|-----------|------------------------------------|
| `float` | A single-precision float (4 bytes, about 7 digits). | `A8 41 AB A5 E3` (class 10, unit 1) |
| `normalized` | An integer and a power of ten: the value with `decimals` decimals. | `88 82 08 62`: 2146 × 10⁻² |
| `integer` | The value rounded to a whole number, in as few bytes as hold it. | `68 15`: 21 |
| `string` | The value as text with `decimals` decimals. | `48 32 31 2E 34 36`: "21.46" |

A value that does not fit as configured (a string longer than the room in the event, an integer too large) is not sent, and the log says why once.

## Examples

The outdoor temperature as CLASS2.MEASUREMENT_FLOAT each 5 minutes, but not when the sensor has been silent for 30 minutes:

```json
"report" : { "class" : 1060, "type" : 6, "unit" : 1, "interval" : "5m", "max-age" : "30m" }
```

A set point when it changes, and each 15 minutes for nodes that start later:

```json
"report" : { "class" : 10, "type" : 6, "sensor-index" : 2, "unit" : 1, "on-change" : true, "interval" : "15m" }
```

A counter that changes often, at most each 10 seconds:

```json
"report" : { "class" : 10, "type" : 1, "coding" : "integer", "on-change" : true, "min-interval" : "10s" }
```

[filename](./bottom-copyright.md ':include')
