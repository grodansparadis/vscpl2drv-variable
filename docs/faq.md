# FAQ

## How fast is it?

Measured with the test program (`build/test-variable`) on a PC with an AMD FX-6350 from 2012:

| What | Time |
|------|------|
| `VSCPWrite` of one event (the time the daemon waits) | 0.6-1.2 µs |
| Events handled until the register has the value | 570 000-820 000 a second |

`VSCPWrite` only copies the event to a queue and returns. A worker thread takes all waiting events at once and checks each against the sources of the variables. A report on change is put in the queue to the host while the variable is updated, so it goes out within a millisecond. Timed reports are checked each 20 ms, so they are at most that late.

On a Raspberry Pi expect it to be several times slower (it is not measured here): still far more events than a VSCP system sends.

## Is anything lost if the power goes?

Persistent variables are saved when the driver stops. With the default `"save-interval" : 0` that is the only time: set `"save-interval" : "10m"` and at most ten minutes of changes are lost. The file is written to a temporary file first and then renamed, so it is never half written.

## How do I see the variables in VSCP Works?

Open a session to the daemon, find the node with *who is there* (it answers with the driver's GUID), and open its configuration: VSCP Works reads the MDF from the node (the embedded MDF) and shows each variable as a register and a remote variable. Set `mdf-url` if you would rather have it fetch the MDF from a web server (write the MDF there with `mdf-path`).

## A variable does not get the value

* Set `"debug" : true` and the log level to `debug`: each event from the host and the number of variables it updated is logged.
* Check `class` and `type` in `source`; with an X1-X4 class the type is the event's type (0-255).
* `sensor-index`, `zone`, `subzone`, `unit` and `guid` must match: remove them one at a time.
* A measurement whose value can not be decoded (too short, a string that is not a number) is skipped.

## A report is not sent

* The log says why once, for example a string that does not fit in the event.
* With `max-age` nothing is sent before the variable's first update, and nothing when it is older than `max-age`.
* The first timed report comes one `interval` after the driver starts.

## Is the configuration of the earlier version read?

Yes: the settings and variables are the same. `report` is new, and times (`save-interval`, `heartbeat-interval`) can now also be written as `"10m"`. On Windows the default persistence file is now *C:/ProgramData/vscp/vscpl2drv-variable/variables.json* (it was *vscpl2drv-variable.json* in the working folder): set `persistence-path` to keep the old file.

[filename](./bottom-copyright.md ':include')
