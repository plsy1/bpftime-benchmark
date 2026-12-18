# The scan copies a warp's records together (2026-12-19)

From gpu/sb-20261218: `bpftime_rec_scan` costs 2.4x per record at 32-B records against 16-B
(1.44x per byte). Likely cause: one thread per slot copies its record word by word, so every
word's load and store strides by the slot size across the warp.

Change (gpu-maps, `layout/recstream/recstream_reader.cu`, the scan only). Each lane still loads
its slot's commit word (acquire) and checks it as before. Then the warp copies the payload words
of its valid slots together: lane j takes word j, j + 32, ... of the warp's consecutive slots
(slot = q / words, word = q % words + 1; a slot's word count comes from its lane by shuffle), so
neighbouring lanes touch neighbouring words. Ordering: the lane's acquire, then `bar.warp.sync`
(the PTX ISA: it guarantees memory ordering among the threads taking part), then the other lanes'
payload loads; another `bar.warp.sync` after the copy, then each lane takes its own slot (CAS) and
writes its tag as before. Faults, counting and everything else unchanged. Words past a slot's
own count are not copied (as before).

Correctness (all required):
1. gpu-maps recwait cases (overflow slow stall gone partial drop words ptx unpub) PASS, the
   control still CAUGHT; RECWAIT_TEST_WORDS=36 overflow PASS.
2. bpftime: regenerated reader PTX header; the 71 reference probe objects' patched PTX
   byte-identical (the scan is in the reader module, not in probe text); suites as before
   (132/133 with the known failure).
3. hotspot on bpftime and Neutrino, and sb: every record delivered, no drops, same counts.

Timing (sb, `../sb/sb.cu` extended to 36 words; 2 passes; no load; scans' GPU time per record):
S in {16, 32, 288}, R 105 k, L so about 16 M records (S 288: 4 M). Then hotspot region, bpftime
(kernelretsnoop port) and Neutrino (block_sched port), 3 runs per build per pass, 2 passes,
old reader (gpu_maps eeb01a8) against new.

Predictions: S 32 per byte within 1.15x of S 16's; S 16 itself within 5% of before or faster;
S 288 per record falls the most. hotspot: bpftime's scans about 180 -> 110-120 ms, region down
by 50 ms or more; Neutrino's about 72 -> 70 ms or less, region not slower than 2%.
Keep if correctness 1-3 hold and no timed item is slower by more than 3%.
