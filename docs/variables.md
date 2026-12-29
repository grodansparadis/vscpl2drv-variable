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
| `type` | The remote variable types of the VSCP specification and the MDF: `bool`, `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `float`, `double`, `string`, `date` or `time`. The synonyms of the VSCP specification (`byte`, `char`, `short`, `integer`, `long`, `ulong`) also work. Required. | |
| `size` | Only for `string`: the number of bytes the string has in register space, 1-1024. | `64` |
| `access` | `"r"`: other nodes can only read the variable. `"rw"`: they can also write it with register writes. Aggregate variables are always read only. | `"r"` |
| `persistent` | `true`: the value is saved and restored when the driver restarts. | `false` |
| `default` | Value at start (if not restored) and after a node reset. A number, `true`/`false`, or a string with a number (`"0x1F"`); text for a `string`, `"YYYY-MM-DD"` for a `date`, `"HH:MM:SS"` for a `time`. | `0`, empty |
| `offset` | Register address of the variable (its most significant byte). Without it the variable is placed right after the previous one (starting at `register-base`). | |
| `unit`, `description` | Free text for the MDF. | |
| `source` | Event(s) that update the variable: one object or an array of objects (the first one that matches is used). | |
| `aggregate` | Makes this an aggregate of another variable (see below). A variable has `source` or `aggregate`, not both. |
| `report` | Send the variable as a measurement event of this node, see [Reports](./reports.md). | |

A variable with neither `source` nor `aggregate` is only changed by register writes (with `"access" : "rw"`).

Values are converted to the type of the variable: integers are rounded to nearest and limited to the range of the type, `bool` is `true` for anything but zero.

### Strings, dates and times

`string`, `date` and `time` are kept in register space as the VSCP specification has them:

| Type | Registers | Value |
|------|-----------|-------|
| `string` | `size` bytes of UTF-8 text, padded with NUL bytes | Text that fits in `size` bytes. Numbers and `true`/`false` written to it are stored as text. |
| `date` | 4: year (16 bits, MSB first), month, day | `"2026-12-29"`. All zero (`""`) means no date. |
| `time` | 3: hour, minute, second | `"13:05:00"` (or `"13:05"`). All zero (`""`) means no time. |

They are not numbers, so they can not take a measurement, be aggregated or be reported as a measurement event. A `source` of one of them must set a fixed `value` (`"source" : { "class" : 20, "type" : 3, "value" : "on" }`).

## Variables created by clients

Clients of the [websocket](./websocket.md) and [text](./text.md) interfaces can create variables while the driver runs (with the `variable-create` right, see [Users and rights](./users.md)) and delete the ones they created. A created variable:

* has one of the types above, is writable (`"rw"`) and has no source, aggregate or report,
* is placed in register space after the last variable, so other nodes read and write it like any other, and is in the MDF,
* if it is persistent, is saved with its definition (in `"created"` in the persistence file) and created again with its value when the driver starts; a variable that is not persistent is gone after a restart.

Variables of the configuration can not be deleted. When the driver starts, created variables are placed again after the variables of the configuration, in the order they were created. A variable can then get a new register address (when one before it was deleted, or the configuration changed), so nodes that use created variables should read the MDF again after a restart.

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
