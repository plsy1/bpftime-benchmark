# A pre-wait that needs no host change (rules, 2026-12-18)

Second step of the order agreed with the user: after the Neutrino wrappers (`RULES-pwn.md`),
can gpu-maps make the pre-waits by itself, loaded with LD_PRELOAD, so that no host changes?
Written before the runs.

## Two candidate mechanisms, tried on the pw microbenchmark (no host, no record stream; the
## pre-wait always applies)

1. `ld_try.so`: plain symbol interposition of `cuMemcpyDtoH_v2` and `cuGetProcAddress_v2`
   (counts its hits). Question: does it see cudart's calls at all? cudart (statically linked)
   opens the driver itself and resolves its entry points through cuGetProcAddress from that
   handle, so interposition may see nothing.
2. `cupti_pw.so`: a CUPTI callback subscriber on the driver API (a documented mechanism, no
   symbol interposition): on entry of the calls that hold launches it waits first (copies: the
   legacy stream; an asynchronous copy to pageable memory: its stream; frees: the context).

Modes: `d2h`, `h2d`, `free`, `freehost`, `async_d2h`, `default_d2h`, `d2h_2d`, plus `stream`
(control). Two runs each.

## Read

- Mechanism 1 is usable only if its hit counts show cudart's calls.
- Mechanism 2 works if in both runs: largest probe launch call at most 5 ms (against about
  1,540 ms without it) and the application's end within 5% of the control.
- Then, only if mechanism 2 works: whether it can coexist with each host (NVBit, Neutrino,
  bpftime) is a separate check (CUPTI allows one subscriber per process; NVBit and profilers
  may hold it).
