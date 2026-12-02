# Changes in vscpl2drv-variable

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- The driver: typed variables (bool, 8/16/32/64-bit signed and unsigned integers, float, double) updated from VSCP events, aggregate variables (mean, median, standard deviation, sum, min, max, count over a period), persistent variables, a Level II register space with the VSCP standard registers, an in-memory MDF, who is there / event interest / embedded MDF responses and a Level II heartbeat
- Optional websocket interface (ws:// or wss://, optional token) to list, get and set variables and get the MDF with JSON messages
- Websocket subscriptions: clients subscribe to some or all variables and get updates pushed (on change, or on every update)
- CMake build, packaging and CI from vscpl2drv-template, unit tests (ctest), man page and sample configuration
- Replaced the external README logo with a locally included, attributed VSCP logo.
- The vscp submodule (vscp) points to the latest vscp master (d75d4f5c6)
- Added some info to the readme (f0da7ac)
- Added submodule (7de6a25)
- Initial commit (4b939a5)

No release has been tagged yet.
