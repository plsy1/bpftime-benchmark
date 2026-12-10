# BPFtime Uprobe Benchmark Results

*Generated on 2026-11-24 04:01:13*

## Environment

- **OS:** Linux 6.12.113+deb13-amd64
- **CPU:** 12th Gen Intel(R) Core(TM) i5-1240P (12 cores, 16 threads)
- **Memory:** 62.39 GB
- **Python:** 3.13.5

## Summary

This benchmark compares three different eBPF execution environments:
- **Kernel Uprobe**: Traditional kernel-based eBPF uprobes
- **Userspace Uprobe**: BPFtime's userspace implementation of uprobes
- **Embedded VM**: BPFtime's embedded eBPF VM

*Times shown in nanoseconds (ns) - lower is better*

### Core Uprobe Performance Summary

| Operation | Kernel Uprobe | Userspace Uprobe | Speedup |
|-----------|---------------|------------------|---------|
| __bench_uprobe | 2878.30 | 332.51 | 8.66x |
| __bench_uretprobe | 3362.26 | 495.93 | 6.78x |
| __bench_uprobe_uretprobe | 3475.28 | 565.08 | 6.15x |

### Kernel vs Userspace eBPF Detailed Comparison

| Operation | Environment | Min (ns) | Max (ns) | Avg (ns) | Std Dev |
|-----------|-------------|----------|----------|----------|---------|
| __bench_array_map_delete | Kernel | 4502.84 | 4530.82 | 4518.90 | 7.18 |
| __bench_array_map_delete | Userspace | 15917.48 | 16820.18 | 16564.40 | 238.81 |
| __bench_array_map_lookup | Kernel | 4692.68 | 4715.15 | 4703.48 | 5.43 |
| __bench_array_map_lookup | Userspace | 1187.10 | 1226.23 | 1199.79 | 13.58 |
| __bench_array_map_update | Kernel | 19189.41 | 19253.32 | 19225.63 | 20.15 |
| __bench_array_map_update | Userspace | 9768.79 | 10832.83 | 10351.30 | 262.80 |
| __bench_hash_map_delete | Kernel | 88865.56 | 89007.37 | 88936.93 | 47.59 |
| __bench_hash_map_delete | Userspace | 36141.84 | 38511.17 | 37105.14 | 741.48 |
| __bench_hash_map_lookup | Kernel | 26425.96 | 26612.18 | 26494.42 | 51.98 |
| __bench_hash_map_lookup | Userspace | 11958.91 | 12519.14 | 12147.52 | 175.29 |
| __bench_hash_map_update | Kernel | 88717.01 | 89326.76 | 88970.81 | 179.34 |
| __bench_hash_map_update | Userspace | 27349.42 | 28620.48 | 27904.62 | 348.06 |
| __bench_per_cpu_array_map_delete | Kernel | 4517.32 | 4568.29 | 4544.37 | 19.64 |
| __bench_per_cpu_array_map_delete | Userspace | 16501.72 | 17126.68 | 16719.26 | 192.90 |
| __bench_per_cpu_array_map_lookup | Kernel | 4701.86 | 4733.60 | 4719.53 | 7.74 |
| __bench_per_cpu_array_map_lookup | Userspace | 3831.82 | 3931.06 | 3868.72 | 39.22 |
| __bench_per_cpu_array_map_update | Kernel | 19096.28 | 19123.89 | 19110.74 | 8.05 |
| __bench_per_cpu_array_map_update | Userspace | 13890.84 | 14341.13 | 14066.39 | 147.37 |
| __bench_per_cpu_hash_map_delete | Kernel | 290589.85 | 291345.32 | 291027.60 | 226.53 |
| __bench_per_cpu_hash_map_delete | Userspace | 64691.98 | 68127.69 | 65683.90 | 1061.30 |
| __bench_per_cpu_hash_map_lookup | Kernel | 32577.50 | 33088.97 | 32851.48 | 165.97 |
| __bench_per_cpu_hash_map_lookup | Userspace | 17791.84 | 18331.40 | 17998.21 | 189.14 |
| __bench_per_cpu_hash_map_update | Kernel | 66787.33 | 67249.71 | 67006.53 | 167.79 |
| __bench_per_cpu_hash_map_update | Userspace | 30593.28 | 31563.49 | 30901.54 | 291.81 |
| __bench_read | Kernel | 46724.23 | 51441.80 | 49999.88 | 1150.67 |
| __bench_read | Userspace | 6116.00 | 6832.41 | 6353.66 | 198.86 |
| __bench_uprobe | Kernel | 2864.79 | 2883.69 | 2878.30 | 5.03 |
| __bench_uprobe | Userspace | 327.23 | 342.31 | 332.51 | 5.49 |
| __bench_uprobe_uretprobe | Kernel | 3465.11 | 3486.89 | 3475.28 | 5.88 |
| __bench_uprobe_uretprobe | Userspace | 554.57 | 584.94 | 565.08 | 11.31 |
| __bench_uretprobe | Kernel | 3344.60 | 3379.49 | 3362.26 | 8.56 |
| __bench_uretprobe | Userspace | 488.83 | 513.47 | 495.93 | 9.24 |
| __bench_write | Kernel | 49352.66 | 49996.96 | 49501.79 | 171.74 |
| __bench_write | Userspace | 6684.36 | 7360.80 | 6921.28 | 197.89 |

### Embedded VM Performance

| Operation | Min (ns) | Max (ns) | Avg (ns) | Std Dev |
|-----------|----------|----------|----------|---------|
| embed | 149.32 | 152.59 | 150.99 | 0.94 |

## Benchmark Metadata

- **Number of runs:** 10
- **Timestamp:** 2026-11-24 04:01:13
- **Total duration:** 1549.90 seconds
