/* P2 of RULES-rec-current.md (2026-11-28): a 64 MiB ARRAY declared before
 * a 1527 map, so that the 1527 map asks for more than the segment has left. */
#include "../tools/pt_common.h"
struct big_value { char b[65536]; };
struct { __uint(type, BPF_MAP_TYPE_ARRAY); __uint(max_entries, 1024); __type(key, u32); __type(value, struct big_value); } big SEC(".maps");
struct rec_value { char b[16]; };
struct { __uint(type, 1527); __uint(max_entries, 16); __type(key, u32); __type(value, struct rec_value); } rb SEC(".maps");
SEC("kretprobe/" K_RMS) int cuda__out_rms() { return 0; }
char LICENSE[] SEC("license") = "GPL";
