# Changes in vscpl2drv-variable

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- Packages: the Raspberry Pi (arm64, armhf) packages have their Depends (`libc6 (>= 2.34)`, `libgcc-s1`, `libstdc++6 (>= 12)`). The packages of 2026.12.8 had none, so apt could install them on systems the driver does not run on (Debian bullseye); the CI checks the glibc version against the library
- CI: pushing a version tag makes the release: the tag is checked against `src/version.h` and README_CHANGES.md, the packages of all platforms are built, and the release is published with its changes, the packages, their SHA256SUMS and the PDF manual (`.github/workflows/release.yml`; run by hand it is a dry run)

## v2026.12.8 - 2026-12-29

- Variables of the types `string` (with a size), `date` and `time`, the remote variable types of the MDF that were missing
- Clients can create variables (persistent or not, of any type) and delete the ones they created; persistent created variables are saved with their definition and created again at start
- Users: with `path-users`, clients log in as a user of a users file in the format of the VSCP server drivers (the daemon's file can be used). New rights `variable-read`, `variable-write` and `variable-create` decide who may read, write and create/delete. Logins with JSON, text commands or HTTP basic auth; `remotes` limit where a user may log in from
- Text interface: `READ`, `CHANGE`, `WRITE`, `AUTO name,CHANGE,ON|OFF`, `AUTO name,TIMER,secs`, `CREATE`, `DELETE`, `LIST`, `MDF` on a TCP port of its own (`tcp`, with optional TLS) and over the websocket
- Websocket: `login`, `create`, `delete` and `timer` (send variables at an interval) requests; `created`, `deleted` and `timer` messages; variables have the time of their last change (`changed`, `change-time`) and ISO times
- Docs: link to the documentation at the top of the README
- vscp library b77097bc: VSCP event dates read from JSON and XML were one month late, and the legacy JSON key `vscpObId` is read
- Reports: a variable can be sent as a measurement event of the node, at an interval and/or when it changes (with a minimum interval), with the class (CLASS1.MEASUREMENT and X1-X4, MEASUREMENT64/32, the zone classes, CLASS1.DATA, CLASS2.MEASUREMENT_STR and MEASUREMENT_FLOAT), type, sensor index, unit, zone and coding (float, normalized, integer, string) set in the configuration, a max-age and a priority.
- Measurements of every class and coding are read (also normalized and string values, the X1-X4 classes and the Level II classes).
- No VSCP helper library, OpenSSL, expat or pthreads needed: the websocket TLS is mongoose's own (two-way TLS with tls.ca still works). The vscp submodule is removed; CMake fetches the VSCP headers at a fixed version.
- Builds and tests for the Raspberry Pi (arm64, armhf) in the CI, a PDF manual, and a manual with docsify on GitHub Pages.
- save-interval and heartbeat-interval also take times like "10m". On Windows the default persistence file is C:/ProgramData/vscp/vscpl2drv-variable/variables.json.
- test-variable tests the driver through the driver API as a node.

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
