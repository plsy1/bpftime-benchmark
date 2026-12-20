#!/bin/bash
# nvb_build.sh GPU_MAPS_SRC OUT: NVBit's gm tools (bsx mtx icx gm_smoke) built against a gpu-maps source tree
set -u
SRC=$1; OUT=$2; N=/home/jetson/src/bpftime-gpu-work/proto/nvbit
rm -rf "$OUT"; mkdir -p "$OUT"; cp -r $N/tools $N/core $N/cmake "$OUT/"
sed -i "/^add_subdirectory(/{/(gm_smoke)\|(icx)\|(mtx)\|(bsx)/!d}" "$OUT/tools/CMakeLists.txt"
sed -i "s#^set(GPU_MAPS_DIR .*)#set(GPU_MAPS_DIR $SRC)#" "$OUT/tools/gm_common/gm_tool.cmake"
export PATH=/usr/local/cuda/bin:$PATH
cmake -S "$OUT/tools" -B "$OUT/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CUDA_ARCHITECTURES=87 -DNVBIT_TOOL_CUDA_ARCHITECTURES=87 > "$OUT/cfg.log" 2>&1 || { tail -5 "$OUT/cfg.log"; exit 1; }
cmake --build "$OUT/build" -j4 --target bsx mtx icx gm_smoke > "$OUT/build.log" 2>&1 || { grep -m5 -A3 error "$OUT/build.log"; exit 1; }
for t in bsx mtx icx gm_smoke; do
  f=$(find "$OUT/build/$t" -name "$t.so"); cuobjdump -sass "$f" | grep -v "^\s*$" | sed 's#/\*[0-9a-f]*\*/##' > "$OUT/$t.sass"
  cuobjdump -res-usage "$f" > "$OUT/$t.res"
done
echo "built $OUT"
