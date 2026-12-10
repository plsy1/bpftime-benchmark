# BPFtime Uprobe Benchmark Results

*Generated on 2026-11-24 03:35:23*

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
| __bench_uprobe | 2877.17 | 317.98 | 9.05x |
| __bench_uretprobe | 3361.39 | 473.67 | 7.10x |
| __bench_uprobe_uretprobe | 3481.43 | 548.99 | 6.34x |

### Kernel vs Userspace eBPF Detailed Comparison

| Operation | Environment | Min (ns) | Max (ns) | Avg (ns) | Std Dev |
|-----------|-------------|----------|----------|----------|---------|
| __bench_array_map_delete | Kernel | 4501.34 | 4533.08 | 4526.29 | 8.86 |
| __bench_array_map_delete | Userspace | 15292.03 | 15791.72 | 15562.05 | 136.38 |
| __bench_array_map_lookup | Kernel | 4678.09 | 4703.66 | 4697.83 | 6.95 |
| __bench_array_map_lookup | Userspace | 14942.61 | 15215.27 | 15006.90 | 100.12 |
| __bench_array_map_update | Kernel | 19185.32 | 19236.02 | 19218.44 | 12.86 |
| __bench_array_map_update | Userspace | 22567.79 | 23042.98 | 22778.41 | 146.59 |
| __bench_hash_map_delete | Kernel | 89171.92 | 89612.55 | 89409.88 | 157.20 |
| __bench_hash_map_delete | Userspace | 44702.73 | 51046.21 | 46757.69 | 1874.77 |
| __bench_hash_map_lookup | Kernel | 27334.07 | 27607.23 | 27433.46 | 80.14 |
| __bench_hash_map_lookup | Userspace | 53116.57 | 56100.38 | 53940.97 | 907.68 |
| __bench_hash_map_update | Kernel | 91577.75 | 92275.76 | 91802.54 | 220.24 |
| __bench_hash_map_update | Userspace | 59374.50 | 63091.29 | 60789.18 | 1064.26 |
| __bench_per_cpu_array_map_delete | Kernel | 4507.07 | 4547.71 | 4530.62 | 10.27 |
| __bench_per_cpu_array_map_delete | Userspace | 15429.20 | 15614.23 | 15538.39 | 56.33 |
| __bench_per_cpu_array_map_lookup | Kernel | 4689.98 | 4724.76 | 4713.62 | 8.60 |
| __bench_per_cpu_array_map_lookup | Userspace | 25349.27 | 27862.72 | 25790.86 | 705.57 |
| __bench_per_cpu_array_map_update | Kernel | 19105.22 | 19129.07 | 19116.38 | 7.47 |
| __bench_per_cpu_array_map_update | Userspace | 46636.37 | 48385.71 | 47066.75 | 458.20 |
| __bench_per_cpu_hash_map_delete | Kernel | 291153.39 | 291613.87 | 291406.74 | 163.71 |
| __bench_per_cpu_hash_map_delete | Userspace | 166975.92 | 167268.65 | 167072.72 | 85.27 |
| __bench_per_cpu_hash_map_lookup | Kernel | 27540.00 | 27781.14 | 27671.13 | 76.00 |
| __bench_per_cpu_hash_map_lookup | Userspace | 116731.82 | 116986.79 | 116856.46 | 88.80 |
| __bench_per_cpu_hash_map_update | Kernel | 65672.46 | 66150.38 | 65956.99 | 127.77 |
| __bench_per_cpu_hash_map_update | Userspace | 182587.60 | 183429.21 | 182866.68 | 205.14 |
| __bench_read | Kernel | 46449.76 | 50042.81 | 47891.43 | 1729.72 |
| __bench_read | Userspace | 4268.31 | 4499.85 | 4366.23 | 61.26 |
| __bench_uprobe | Kernel | 2851.14 | 2884.02 | 2877.17 | 8.93 |
| __bench_uprobe | Userspace | 314.99 | 323.26 | 317.98 | 2.89 |
| __bench_uprobe_uretprobe | Kernel | 3460.56 | 3488.15 | 3481.43 | 7.62 |
| __bench_uprobe_uretprobe | Userspace | 543.14 | 557.51 | 548.99 | 4.29 |
| __bench_uretprobe | Kernel | 3334.90 | 3370.09 | 3361.39 | 9.33 |
| __bench_uretprobe | Userspace | 470.72 | 481.26 | 473.67 | 2.95 |
| __bench_write | Kernel | 49263.62 | 49415.82 | 49363.88 | 46.32 |
| __bench_write | Userspace | 3897.77 | 3922.94 | 3902.50 | 7.52 |

### Embedded VM Performance

| Operation | Min (ns) | Max (ns) | Avg (ns) | Std Dev |
|-----------|----------|----------|----------|---------|
| embed | 150.82 | 152.69 | 151.59 | 0.62 |

## Benchmark Metadata

- **Number of runs:** 10
- **Timestamp:** 2026-11-24 03:35:23
- **Total duration:** 2422.93 seconds
