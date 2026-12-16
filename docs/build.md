# Build the driver from source

The driver is built with CMake 3.16 or later and a C++20 compiler. [mongoose](https://github.com/cesanta/mongoose) (the websocket server, with its own TLS), [spdlog](https://github.com/gabime/spdlog), [nlohmann/json](https://github.com/nlohmann/json) and the VSCP headers are fetched by CMake (`FetchContent`), each at a fixed version: no other library is needed, on any system. pandoc makes the man page (Linux, macOS); without it the man page is skipped.

## Linux and the Raspberry Pi

```bash
sudo apt install build-essential cmake git pandoc
git clone https://github.com/grodansparadis/vscpl2drv-variable.git
cd vscpl2drv-variable
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build
sudo cmake --install build
```

`./build-unix.sh` does the same as a debug build. Packages: `cd build && cpack -G DEB` (or `TGZ`).

### Cross-compiling for the Raspberry Pi

On a Debian bookworm PC (the base of Raspberry Pi OS 12), for 64-bit Raspberry Pi OS (arm64):

```bash
sudo apt install cmake pandoc g++-aarch64-linux-gnu
cmake -S . -B build-arm64 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
  -DCPACK_DEBIAN_PACKAGE_ARCHITECTURE=arm64
cmake --build build-arm64 --parallel
cpack --config build-arm64/CPackConfig.cmake -G DEB -B build-arm64/packages
```

For 32-bit Raspberry Pi OS (armhf) use `g++-arm-linux-gnueabihf`, `arm-linux-gnueabihf` and `CMAKE_SYSTEM_PROCESSOR=armv7l`. The tests run on the PC with QEMU (`qemu-user-static`): `qemu-aarch64-static -L /usr/aarch64-linux-gnu build-arm64/test-variable build-arm64/libvscpl2drv-variable.so` (and `build-arm64/test-varstore`). The CI builds both this way.

## Windows

With Visual Studio 2022 (the "Desktop development with C++" workload) and CMake:

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release
cd build && cpack -G ZIP -C Release
```

## macOS

With the Xcode command line tools (`xcode-select --install`) and CMake (`brew install cmake`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
cmake --build build --parallel
ctest --test-dir build
```

## The tests

The build makes two test programs:

* *test-varstore* checks the variables on their own: the types and their conversions, sources and filters, aggregates over periods, the register space and the standard registers, a node reset, the MDF, persistence and the websocket commands.
* *test-variable* checks the reports (each class and coding, decoded again), then loads the driver through the Level II driver API and talks to it as a node: variables from events, timed reports and reports on change (with `min-interval` and `max-age`), register reads and writes, *who is there*, the websocket (the token, get, set, subscriptions), that 100 000 events are handled quickly, that persistent variables are there after a restart, and that bad configurations are refused.

```bash
build/test-varstore
build/test-variable build/libvscpl2drv-variable.so
```

They take a few seconds.

[filename](./bottom-copyright.md ':include')
