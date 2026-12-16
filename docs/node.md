# The node

The driver is a Level II node with the GUID it is given: other nodes and tools (VSCP Works) read its variables as registers and remote variables, as from any other node.

## Register space

Each variable is stored in register space **most significant byte first**, as the VSCP specification stores remote variables, in as many registers as its type takes (`bool` and 8-bit types 1, 16-bit 2, 32-bit and `float` 4, 64-bit and `double` 8). `float` and `double` are IEEE-754. A `bool` is 0 or 1. Registers without a variable read as 0. The register space is not paged (page 0).

Write all bytes of a multi byte variable in one write event. The variable gets its new value when the whole write is done.

The standard registers:

| Address | Description |
|---------|-------------|
| 0xFFFF0000-0xFFFF0001 | Max frame size, 512 (read only). |
| 0xFFFFFF80 | Alarm status, always 0. |
| 0xFFFFFF81-0xFFFFFF82 | VSCP major/minor version. |
| 0xFFFFFF83 | Error counter (writable). |
| 0xFFFFFF84-0xFFFFFF88 | User id (writable, persistent). |
| 0xFFFFFF89-0xFFFFFF90 | Manufacturer device id and sub device id. |
| 0xFFFFFF91 | Nickname, 0xFF (a Level II node has none). |
| 0xFFFFFF92-0xFFFFFF93 | Page select (writable, not used). |
| 0xFFFFFF94-0xFFFFFF96 | Firmware version: year (two digits), month, patch of the driver version. |
| 0xFFFFFF97 | Boot loader, 0xFF (none). |
| 0xFFFFFFA2 | Node reset: write 0x55 and then 0xAA within one second to set all variables to their defaults (and clear the user id, error counter and running aggregation periods). |
| 0xFFFFFFD0-0xFFFFFFDF | GUID. |
| 0xFFFFFFE0-0xFFFFFFFF | MDF URL (`mdf-url`), zeros when the MDF is embedded. |

## Events the driver answers

| Request | Response |
|---------|----------|
| CLASS2.PROTOCOL, Type=1, read register (GUID of the node) | CLASS2.PROTOCOL, Type=3 |
| CLASS2.PROTOCOL, Type=2, write register (GUID of the node) | CLASS2.PROTOCOL, Type=3 with the registers read back |
| CLASS2.PROTOCOL, Type=43/44, read/write register direct | CLASS2.PROTOCOL, Type=3 |
| CLASS1.PROTOCOL, Type=31, who is there (all nodes or the GUID of the node) | CLASS2.PROTOCOL, Type=32 |
| CLASS1.PROTOCOL, Type=33, get decision matrix info | CLASS2.PROTOCOL, Type=34, no decision matrix |
| CLASS1.PROTOCOL, Type=35, get embedded MDF | CLASS2.PROTOCOL, Type=36, the MDF in frames of 508 bytes |
| CLASS1.PROTOCOL, Type=40, get event interest | CLASS2.PROTOCOL, Type=41, the classes/types of the sources and the protocol classes |

The CLASS1.PROTOCOL requests other than *who is there* must carry the GUID of the node: as CLASS2.LEVEL1.PROTOCOL (GUID in the first 16 data bytes), or as CLASS1.PROTOCOL with the GUID as data. A read returns at most 508 registers.

## MDF

The MDF is generated from the configuration. It is a Level 2 MDF with a register entry (`type="block"` with a `span` for multi byte variables) and a remote variable (`<remotevar>`, with type, default, offset and access) for each variable. The standard registers are not listed. Get it with the *get embedded MDF* request or set `mdf-path` to have it written to a file when the driver starts.

[filename](./bottom-copyright.md ':include')
