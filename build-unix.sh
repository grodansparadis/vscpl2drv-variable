#!/bin/bash
# Linux build script for vscpl2drv-variable

mkdir -p build
cd build

# Configure with Unix Makefiles
cmake .. -DCMAKE_BUILD_TYPE=Debug

# Build the project
make

echo "Build completed!"
