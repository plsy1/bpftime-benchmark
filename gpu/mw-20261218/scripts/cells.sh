# cells.sh: the workloads of the multi-workload round (sourced). cell -> command, cwd, kernel
RB=/home/jetson/src/workloads/rodinia-bin; RD=/home/jetson/src/workloads/rodinia-data
MB=/home/jetson/src/bpftime-gpu-work/proto/mbench
cell_setup() {
  case $1 in
    hot)  VCMD="$RB/hotspot_t 1024 2 1000 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB; KN=_Z14calculate_tempiPfS_S_iiiiffffff ;;
    ludi) VCMD="$RB/lud -s 2048"; VDIR=$RB; KN=_Z12lud_internalPfii ;;
    csg)  VCMD="$MB/cutlass/mb_cutlass sgemm 90"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_csg.txt) ;;
    # small forms for the per-instruction NVBit tools (the full forms do not finish under them)
    hots) VCMD="$RB/hotspot_t 1024 2 20 $RD/temp_1024 $RD/power_1024 /dev/null"; VDIR=$RB; KN=_Z14calculate_tempiPfS_S_iiiiffffff ;;
    luds) VCMD="$RB/lud -s 512"; VDIR=$RB; KN=_Z12lud_internalPfii ;;
    csgs) VCMD="$MB/cutlass/mb_cutlass sgemm 1"; VDIR=$MB/cutlass; KN=$(cat /home/jetson/src/bpftime-gpu-work/proto/mw/k_csg.txt) ;;
    *) return 1 ;;
  esac
}
metric() { grep -oE '^(Region-ms|Time consumed\(ms\)): [0-9.]+|^MB-METRIC ms=[0-9.]+' "$1" | tail -1 | grep -oE '[0-9.]+$'; }
