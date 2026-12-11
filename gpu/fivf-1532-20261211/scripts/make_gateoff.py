#!/usr/bin/env python3
"""RULES-fivf.md amendment A1: the gate-off variant of a build's mo1532 PTX dump. Only the probe
gate's load changes: it reads a new zero-initialised .global word instead of
__bpftime_probes_enabled (p0: ld.global; s10: ld.const), so the probe stays compiled in and returns
at run time. usage: make_gateoff.py SRC.ptx DST.ptx p0|s10   (DST keeps SRC's name: the override key)"""
import sys
src, dst, b = sys.argv[1:4]
t = open(src).read()
old = {'p0': 'ld.global.u32 \t%bpftime_on, [__bpftime_probes_enabled];',
       's10': 'ld.const.u32 \t%bpftime_on, [__bpftime_probes_enabled];'}[b]
n = t.count(old)
assert n >= 1, (b, 'gate load not found')
t = t.replace(old, 'ld.global.u32 \t%bpftime_on, [__fivf_gate_zero];')
anchor = '.visible .global .align 4 .u32 __bpftime_module_comm_lock;'
assert t.count(anchor) == 1
t = t.replace(anchor, anchor + '\n.visible .global .align 4 .u32 __fivf_gate_zero = 0;')
open(dst, 'w').write(t)
print(b, 'gate loads replaced:', n)
