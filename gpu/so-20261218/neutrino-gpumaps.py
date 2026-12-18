"""gpu_maps (X3) for Neutrino's patcher: the map model's C emitters. Imported by
probe/cuda.py only for a probe that uses one of these maps, so a kernel without them pays
neither the import nor the compile of this code (cuda.py runs as a script, uncached)."""
import os
import ctypes
import itertools
from neutrino.common import Map

workdir = None  # set by cuda.py before the first call


# ---- X3 (bpftime gpu_maps, plan gpu/extract-plan-20261214): a map of type
# "stream" is the map model's record stream. It adds no kernel parameter and
# no per-launch buffer; SAVE stores the fields into an 8-aligned .local buffer
# and splices the layer's record output, with the stream's device block and
# packed info the hook driver wrote to <kernel dir>/gpumaps.desc before this
# process was forked. The layer's device functions go once before the
# module's first function.
_GM_LIB = None
_GM_SEQ = itertools.count(1) # labels are unique per site (one exit probe per ret;)
def _gm_lib():
    global _GM_LIB
    if _GM_LIB is None:
        _GM_LIB = ctypes.CDLL(os.environ["GPU_MAPS_EMIT_LIB"])
        _GM_LIB.gpu_maps_c_record_output.restype = ctypes.c_void_p
        _GM_LIB.gpu_maps_c_record_output.argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_int, ctypes.c_int,
            ctypes.c_int64, ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_int)]
        _GM_LIB.gpu_maps_c_free.argtypes = [ctypes.c_void_p]
        _GM_LIB.gpu_maps_c_recstream_ptx.restype = ctypes.c_char_p
        for fn in ("gpu_maps_c_sum_lookup", "gpu_maps_c_array_lookup"):
            getattr(_GM_LIB, fn).restype = ctypes.c_void_p
            getattr(_GM_LIB, fn).argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64,
                                             ctypes.c_int, ctypes.c_char_p, ctypes.c_char_p]
        _GM_LIB.gpu_maps_c_hash_lookup.restype = ctypes.c_void_p
        _GM_LIB.gpu_maps_c_hash_lookup.argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_int,
                                                   ctypes.c_char_p, ctypes.c_char_p]
        _GM_LIB.gpu_maps_c_hash_update.restype = ctypes.c_void_p
        _GM_LIB.gpu_maps_c_hash_update.argtypes = [ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_int,
                                                   ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p]
        _GM_LIB.gpu_maps_c_devhash_ptx.restype = ctypes.c_char_p
        _GM_LIB.gpu_maps_c_slot_add.restype = ctypes.c_void_p
        _GM_LIB.gpu_maps_c_slot_add.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int]
    return _GM_LIB
_GM_DESC = None
def _gm_desc() -> tuple[int, int]:
    """(base, packed) of the stream, from the hook driver's descriptor file"""
    global _GM_DESC
    if _GM_DESC is None:
        with open(os.path.join(os.path.dirname(os.path.abspath(workdir)), "gpumaps.desc")) as f:
            base, packed = f.read().split()[:2]
        _GM_DESC = (int(base, 0), int(packed, 0))
    return _GM_DESC
_GM_MAPS = None
def _gm_maps() -> dict:
    """X4: the arrays the hook driver opened: {"sum": (base, shards), "perthread": (base, threads)}"""
    global _GM_MAPS
    if _GM_MAPS is None:
        _GM_MAPS = {}
        with open(os.path.join(os.path.dirname(os.path.abspath(workdir)), "gpumaps.desc")) as f:
            for line in f.read().split("\n")[1:]:
                p = line.split()
                if len(p) == 3:
                    _GM_MAPS[p[0]] = (int(p[1], 0), int(p[2], 0))
                elif len(p) == 4: # X5: hash base shards max_entries
                    _GM_MAPS[p[0]] = (int(p[1], 0), int(p[2], 0), int(p[3], 0))
    return _GM_MAPS
def array_save(map_: Map, items: list[str], pred: str) -> str:
    """X4: SAVE on a "sum" (1531) or "perthread" (1532) map adds its one u64 field to key 0
    (the sum: the calling thread's shard; the per-thread array: the calling thread's slot),
    with the layer's lookup and add."""
    assert len(items) == 1 and map_.regs[0].dtype == "u64", f"{map_.name}: one u64 field"
    n = next(_GM_SEQ)
    lib = _gm_lib()
    base, geo = _gm_maps()[map_.type]
    a = f"%gma_{n}"
    if map_.type == "sum":
        t = lib.gpu_maps_c_sum_lookup(base, 8, 1, geo, n, b"0", a.encode())
    else:
        t = lib.gpu_maps_c_array_lookup(base, 8, 1, geo, n, b"0", a.encode())
    assert t, "gpu_maps lookup failed"
    look = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    t = lib.gpu_maps_c_slot_add(a.encode(), items[0].strip().encode(), None, n)
    assert t, "gpu_maps add failed"
    add = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    out = [f"{{ // gpu_maps {map_.type} add, map {map_.name}", f".reg .b64 {a};", f".reg .pred %gmap_{n};"]
    if pred:
        out.append(f"@!{pred.strip()[1:]} bra $Lgm_skip_{n};")
    out.append(look)
    out.append(f"setp.eq.u64 %gmap_{n}, {a}, 0;")
    out.append(f"@%gmap_{n} bra $Lgm_skip_{n};")
    out.append(add)
    out.append(f"$Lgm_skip_{n}:")
    out.append("}")
    return "\n".join(out)

def sumk_save(map_: Map, items: list[str], pred: str) -> str:
    """SAVE [ map ] { key, value } on a keyed "sumk" (1531) map: add value to the calling
    thread's shard of the key, with the layer's lookup and add (a key past the map: no add)."""
    assert len(items) == 2 and all(r.dtype == "u64" for r in map_.regs), f"{map_.name}: key, value (u64)"
    n = next(_GM_SEQ)
    lib = _gm_lib()
    base, shards, entries = _gm_maps()["sumk"]
    k, a = f"%gmk_k{n}", f"%gmk_a{n}"
    t = lib.gpu_maps_c_sum_lookup(base, 8, entries, shards, n, k.encode(), a.encode())
    assert t, "gpu_maps sum lookup failed"
    look = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    t = lib.gpu_maps_c_slot_add(a.encode(), items[1].strip().encode(), None, n)
    assert t, "gpu_maps add failed"
    add = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    out = [f"{{ // gpu_maps keyed sum add, map {map_.name}", f".reg .b64 {a};", f".reg .b32 {k};", f".reg .pred %gmkp_{n};"]
    if pred:
        out.append(f"@!{pred.strip()[1:]} bra $Lgm_skip_{n};")
    out.append(f"cvt.u32.u64 {k}, {items[0].strip()};")
    out += [look, f"setp.eq.u64 %gmkp_{n}, {a}, 0;", f"@%gmkp_{n} bra $Lgm_skip_{n};", add, f"$Lgm_skip_{n}:", "}"]
    return "\n".join(out)

def hash_save(map_: Map, items: list[str], pred: str) -> str:
    """X5: SAVE [ map ] { key, value } on a "hash" (1533) map: insert key with 0 if absent
    (BPF_NOEXIST), then add value to the calling thread's shard of the key's row, with the layer's
    insert, lookup and add."""
    assert len(items) == 2 and all(r.dtype == "u64" for r in map_.regs), f"{map_.name}: key, value (u64)"
    n = next(_GM_SEQ)
    lib = _gm_lib()
    base, shards, max_entries = _gm_maps()["hash"]
    k, a, r, vp = f"%gmh_k{n}", f"%gmh_a{n}", f"%gmh_r{n}", f"%gmh_v{n}"
    # the insert takes the value's address (as an eBPF update's stack slot): a zero in .local
    t = lib.gpu_maps_c_hash_update(base, max_entries, shards, n, k.encode(), vp.encode(), b"1", r.encode())
    assert t, "gpu_maps hash update failed"
    upd = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    t = lib.gpu_maps_c_hash_lookup(base, max_entries, shards, n, k.encode(), a.encode())
    assert t, "gpu_maps hash lookup failed"
    look = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    t = lib.gpu_maps_c_slot_add(a.encode(), items[1].strip().encode(), None, n)
    add = ctypes.string_at(t).decode(); lib.gpu_maps_c_free(t)
    out = [f"{{ // gpu_maps hash add, map {map_.name}", f".reg .b64 {a}, {r}, {vp};", f".reg .b32 {k};",
           f".reg .pred %gmhp_{n};", f".local .align 8 .b8 gmhz_{n}[8];"]
    if pred:
        out.append(f"@!{pred.strip()[1:]} bra $Lgm_skip_{n};")
    out.append(f"cvt.u32.u64 {k}, {items[0].strip()};")
    out.append(f"st.local.u64 [gmhz_{n}], 0;")
    out.append(f"mov.u64 {vp}, gmhz_{n};")
    out.append(f"cvta.local.u64 {vp}, {vp};")
    out += [upd, look, f"setp.eq.u64 %gmhp_{n}, {a}, 0;", f"@%gmhp_{n} bra $Lgm_skip_{n};", add, f"$Lgm_skip_{n}:", "}"]
    return "\n".join(out)

def stream_save(map_: Map, items: list[str], pred: str) -> str:
    """SAVE on a stream map: fields into .local, then the layer's record output.
    pred: the probe's predicate ("" or "@%leader " / "@%joint_pred "); the whole
    block is skipped by a branch since the emitted text has labels and a call."""
    n = next(_GM_SEQ)
    base, packed = _gm_desc()
    out = [f"{{ // gpu_maps record stream output, map {map_.name}"]
    out.append(f".local .align 8 .b8 gmrec_{n}[{map_.size}];")
    out.append(f".reg .b64 %gmp_{n}, %gmr_{n};")
    if pred:
        p = pred.strip()[1:]
        out.append(f"@!{p} bra $Lgm_skip_{n};")
    off, u32_idx = 0, 1
    for item, reg in zip(items, map_.regs):
        item = item.strip()
        if reg.dtype == "u64":
            out.append(f"st.local.u64 [gmrec_{n}+{off}], {item};"); off += 8
        elif reg.dtype == "u32":
            out.append(f"cvt.u32.u64 %{map_.name}_u32_{u32_idx}, {item};")
            out.append(f"st.local.u32 [gmrec_{n}+{off}], %{map_.name}_u32_{u32_idx};"); off += 4; u32_idx += 1
        else:
            raise NotImplementedError
    assert off == map_.size, f"{map_.name}: fields fill {off} of {map_.size} bytes"
    out.append(f"mov.u64 %gmp_{n}, gmrec_{n};")
    out.append(f"cvta.local.u64 %gmp_{n}, %gmp_{n};")
    lib = _gm_lib()
    emitted = ctypes.c_int(0)
    t = lib.gpu_maps_c_record_output(base, packed, 0, n, map_.size, 1, f"%gmp_{n}".encode(), f"%gmr_{n}".encode(), ctypes.byref(emitted))
    assert t, "gpu_maps record output failed"
    out.append(ctypes.string_at(t).decode())
    lib.gpu_maps_c_free(t)
    if pred:
        out.append(f"$Lgm_skip_{n}:")
    out.append("}")
    return "\n".join(out)
