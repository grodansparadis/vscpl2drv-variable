# Variables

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
| `aggregate` | Makes this an aggregate of another variable (see below). A variable has `source` or `aggregate`, not both. |
| `report` | Send the variable as a measurement event of this node, see [Reports](./reports.md). | |

A variable with neither `source` nor `aggregate` is only changed by register writes (with `"access" : "rw"`).

Values are converted to the type of the variable: integers are rounded to nearest and limited to the range of the type, `bool` is `true` for anything but zero.

## Source

| Key | Description |
|-----|-------------|
| `class` | VSCP class. Required. |
| `type` | VSCP type. Without it all types of the class match. |
| `guid` | GUID of the sender, 16 hex bytes separated by `:`; `*` for a byte that can be anything (`"FF:FF:FF:FF:FF:FF:FF:FE:*:*:*:*:*:*:*:*"`). Without it events from all senders match. |
| `sensor-index`, `zone`, `subzone` | Must be equal to those of the event. For measurements they are taken from the measurement; for other events from data bytes 0, 1 and 2 (index, zone, subzone, after the GUID of CLASS2.LEVEL1 events), as most VSCP events have them. |
| `unit` | Measurement unit (0-3 for Level I). Only measurements match. |
| `value` | Set the variable to this value when the event comes. Without it the event must be a measurement and its value is used. |
| `factor`, `offset` | The variable gets `measurement * factor + offset`. Default 1 and 0. |

Measurements are read from CLASS1.MEASUREMENT, CLASS1.DATA, CLASS1.MEASUREZONE, CLASS1.SETVALUEZONE, CLASS1.MEASUREMENT64, CLASS1.MEASUREMENT32, their X1-X4 classes, their CLASS2.LEVEL1 forms (class + 512), CLASS2.MEASUREMENT_STR and CLASS2.MEASUREMENT_FLOAT, with every data coding (bits, byte, string, integer, normalized integer, float). For the X1-X4 classes `type` is the event's type (0-255).

## Aggregate

```json
"aggregate" : { "variable" : "outdoor_temperature", "function" : "mean", "period" : "1h" }
```

| Key | Description |
|-----|-------------|
| `variable` | Name of the variable whose values are aggregated. It can be another aggregate (for example the daily max of the hourly means). |
| `function` | `mean`, `median`, `stddev` (sample standard deviation, 0 for one value), `sum`, `min`, `max` or `count` (number of values). |
| `period` | Length of the period: seconds, or a string `"30s"`, `"15m"`, `"1h"`, `"1d"`. |

Every value the source variable gets during the period is used, also when it is the same as before. Periods are aligned to UTC: a `"1h"` period runs from the start of an hour to the start of the next, a `"1d"` period from 00:00 to 00:00 UTC. When a period is done the result is written to the aggregate variable; a period without values leaves the variable as it was. The values of the running period are kept in memory only (only the median keeps the values themselves; the others keep running sums) and are lost if the driver is stopped.

[filename](./bottom-copyright.md ':include')
