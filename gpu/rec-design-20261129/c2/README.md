# Check C2 of STAGE1.md (2026-12-02): forms and board facts, no timing

- Board: Jetson Orin Nano, sm_87, CUDA 13.2 (`c2_board.c`, driver API; output `c2_board.txt`).
- **Memory synchronization domains: 1.** The type is not refused (STAGE1 section 11, SPEC 5.1).
- **Pinned staging: `cuMemAllocHost`'s host pointer equals `cuMemHostGetDevicePointer`'s result**
  at 4 KiB, 64 KiB, 1 MiB and 16 MiB. STAGE1 section 5: pinned staging written by the scan kernel;
  the device-staging variant is not needed. (`CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM` is 0: that
  concerns `cuMemHostRegister`ed memory, which the staging does not use.)
- Unified addressing 1; host-native atomics 1; compute capability 8.7.
- **Forms** (`forms.txt`: ptxas for sm_87 of `../../rcost/build/rc_reader_k.ptx`, the reader kernels
  that ran inside llama-bench in `rec-cost-20261201`):
  - the seal `atom.acq_rel.gpu.global.exch.b64` -> `MEMBAR.ALL.GPU; ATOMG.E.EXCH.64.STRONG.GPU;
    CCTL.IVALL` (accepted; the release half is the fence before, the acquire half the
    invalidation after);
  - the scan's `ld.acquire.gpu.global.u64` -> `LDG.E.64.STRONG.GPU; CCTL.IVALL`;
  - the take `atom.relaxed.gpu.global.cas.b64` (through `atomicCAS`) -> `ATOMG.E.CAS.64.STRONG.GPU`;
  - the commit `st.release.gpu.global.u64` -> `MEMBAR.ALL.GPU; STG.E.64.STRONG.GPU`;
  - the writer's forms (`atom.acq_rel.gpu.global.add.u64`, `ld.relaxed.gpu`, `red.relaxed.gpu`):
    `../../rcost/forms.txt` (`ATOMG.E.ADD.64.STRONG.GPU` warp-merged, `RED.E.ADD.64.STRONG.GPU`).
- Registers and occupancy of a routed helper-25 probe on the four llama.cpp kernels: not checked
  here (they need the routing pass, step 6 of the build); measured cost of the hand-written writer
  in `rec-cost-20261201`.
