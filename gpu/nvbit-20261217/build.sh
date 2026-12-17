#!/bin/bash
# build.sh: NVBit 1.8.2's tools and test app (copied from refs-untrusted; cmake minimum lowered to 3.28)
set -eu
cd "$(dirname "$0")"
export PATH=/usr/local/cuda/bin:$PATH
cmake -S tools -B build-tools -DCMAKE_BUILD_TYPE=Release -DCMAKE_CUDA_ARCHITECTURES=87 -DNVBIT_TOOL_CUDA_ARCHITECTURES=87 > build-tools.log 2>&1 || { tail -20 build-tools.log; exit 1; }
cmake --build build-tools -j4 >> build-tools.log 2>&1 || { grep -m5 -B2 -A5 error build-tools.log; exit 1; }
cmake -S test-apps/vectoradd -B build-va -DCMAKE_CUDA_ARCHITECTURES=87 > build-va.log 2>&1 && cmake --build build-va -j4 >> build-va.log 2>&1 || { tail -20 build-va.log; exit 1; }
find build-tools -name "*.so" | sort; find build-va -maxdepth 2 -type f -executable | head
