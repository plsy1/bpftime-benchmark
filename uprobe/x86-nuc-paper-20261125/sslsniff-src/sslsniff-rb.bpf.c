// SPDX-License-Identifier: (LGPL-2.1 OR BSD-2-Clause)
// Copyright (c) 2023 Yusheng Zheng
//
// Based on sslsniff from BCC by Adrian Lopez & Mark Drayton.
// 15-Aug-2023   Yusheng Zheng   Created this.
#include <vmlinux.h>
#include <bpf/bpf_core_read.h>
#include <bpf/bpf_endian.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include "sslsniff.h"

#ifndef BPF_UPROBE
#define BPF_UPROBE BPF_KPROBE
#endif
#ifndef BPF_URETPROBE
#define BPF_URETPROBE BPF_KRETPROBE
#endif


/* Paper R1 (12-06, reviewer A W1b): BPF ring buffer instead of the perf event array, same total size as the
 * perf buffers (16 pages x 16 CPUs = 1 MiB). rb_flags: 0 = adaptive wakeup (default), BPF_RB_NO_WAKEUP via the
 * loader. A failed output is counted per CPU in rb_lost, so the audit still sees every loss. */
struct {
    __uint(type, BPF_MAP_TYPE_RINGBUF);
    __uint(max_entries, 1 << 20);
} rb_SSL_events SEC(".maps");
struct {
    __uint(type, BPF_MAP_TYPE_PERCPU_ARRAY);
    __uint(max_entries, 1);
    __type(key, __u32);
    __type(value, __u64);
} rb_lost SEC(".maps");
const volatile __u64 rb_flags = 0;
static __always_inline void rb_out(void *data, __u64 size)
{
    if (bpf_ringbuf_output(&rb_SSL_events, data, size, rb_flags)) {
        __u32 z = 0;
        __u64 *c = bpf_map_lookup_elem(&rb_lost, &z);
        if (c)
            (*c)++;
    }
}

#define BASE_EVENT_SIZE ((size_t)(&((struct probe_SSL_data_t *)0)->buf))
#define EVENT_SIZE(X) (BASE_EVENT_SIZE + ((size_t)(X)))
#define MAX_ENTRIES 10240

/* Path ablation (July 2026 V1-V4): 1 = probes return at once; 2 = + helpers,
 * maps and event metadata; 3 = + bpf_probe_read_user; 4 = + perf output (full). */
#ifndef SSLSNIFF_STAGE
#define SSLSNIFF_STAGE 4
#endif

/* Stage-2 leave-one-out switches (each removes one group, values become constants):
 * NO_UID: bpf_get_current_uid_gid; NO_META: pid_tgid, ktime_get_ns, get_current_comm;
 * NO_HASH: bufs/start_ns update, lookup, delete; NO_PCPU: per-CPU ssl_data lookup
 * (the event is assembled in a global .bss struct instead). */
#ifndef SSLSNIFF_NO_UID
#define SSLSNIFF_NO_UID 0
#endif
#ifndef SSLSNIFF_NO_META
#define SSLSNIFF_NO_META 0
#endif
#ifndef SSLSNIFF_NO_HASH
#define SSLSNIFF_NO_HASH 0
#endif
#ifndef SSLSNIFF_NO_PCPU
#define SSLSNIFF_NO_PCPU 0
#endif
#define PID_TGID() (SSLSNIFF_NO_META ? 0x100000001ULL : bpf_get_current_pid_tgid())
#define UID_GID() (SSLSNIFF_NO_UID ? 0 : bpf_get_current_uid_gid())
#define KTIME() (SSLSNIFF_NO_META ? 1ULL : bpf_ktime_get_ns())

#define min(x, y)                      \
    ({                                 \
        typeof(x) _min1 = (x);         \
        typeof(y) _min2 = (y);         \
        (void)(&_min1 == &_min2);      \
        _min1 < _min2 ? _min1 : _min2; \
    })

struct {
    __uint(type, BPF_MAP_TYPE_PERCPU_ARRAY);
    __uint(max_entries, 1);
    __type(key, u32);
    __type(value, struct probe_SSL_data_t);
} ssl_data SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_HASH);
    __uint(max_entries, MAX_ENTRIES);
    __type(key, __u32);
    __type(value, __u64);
} start_ns SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_HASH);
    __uint(max_entries, MAX_ENTRIES);
    __type(key, __u32);
    __type(value, __u64);
} bufs SEC(".maps");

#if SSLSNIFF_NO_PCPU
/* A byte array keeps the user-space skeleton independent of the struct definition. */
char ssl_data_global[sizeof(struct probe_SSL_data_t)] __attribute__((aligned(8)));
#define SSL_DATA() ((struct probe_SSL_data_t *)ssl_data_global)
#else
#define SSL_DATA() ((struct probe_SSL_data_t *)bpf_map_lookup_elem(&ssl_data, &zero))
#endif

SEC("uprobe/do_handshake")
int BPF_UPROBE(probe_SSL_rw_enter, void *ssl, void *buf, int num) {
    if (SSLSNIFF_STAGE == 1)
        return 0;
    u64 pid_tgid = PID_TGID();
    u32 pid = pid_tgid >> 32;
    u32 tid = pid_tgid;
    u32 uid = UID_GID();
    u64 ts = KTIME();

    /* store arg info for later lookup */
    if (!SSLSNIFF_NO_HASH) {
        bpf_map_update_elem(&bufs, &tid, &buf, BPF_ANY);
        bpf_map_update_elem(&start_ns, &tid, &ts, BPF_ANY);
    }
    return 0;
}

static __always_inline int SSL_exit(struct pt_regs *ctx, int rw) {
    if (SSLSNIFF_STAGE == 1)
        return 0;
    int ret = 0;
    u32 zero = 0;
    u64 pid_tgid = PID_TGID();
    u32 pid = pid_tgid >> 32;
    u32 tid = (u32)pid_tgid;
    u32 uid = UID_GID();
    u64 ts = KTIME();

    /* store arg info for later lookup */
    u64 dummy = 0;
    u64 *bufp = SSLSNIFF_NO_HASH ? &dummy : bpf_map_lookup_elem(&bufs, &tid);
    if (bufp == 0)
        return 0;

    u64 *tsp = SSLSNIFF_NO_HASH ? &dummy : bpf_map_lookup_elem(&start_ns, &tid);
    if (!tsp)
        return 0;
    u64 delta_ns = ts - *tsp;

    int len = PT_REGS_RC(ctx);
    if (len <= 0)  // no data
        return 0;

    struct probe_SSL_data_t *data = SSL_DATA();
    if (!data)
        return 0;

    data->timestamp_ns = ts;
    data->delta_ns = delta_ns;
    data->pid = pid;
    data->tid = tid;
    data->uid = uid;
    data->len = (u32)len;
    data->buf_filled = 0;
    data->rw = rw;
    data->is_handshake = false;
    u32 buf_copy_size = min((size_t)MAX_BUF_SIZE, (size_t)len);

    if (!SSLSNIFF_NO_META)
        bpf_get_current_comm(&data->comm, sizeof(data->comm));

    if (SSLSNIFF_STAGE >= 3 && bufp != 0)
        ret = bpf_probe_read_user(&data->buf, buf_copy_size, (char *)*bufp);

    if (!SSLSNIFF_NO_HASH) {
        bpf_map_delete_elem(&bufs, &tid);
        bpf_map_delete_elem(&start_ns, &tid);
    }

    if (!ret)
        data->buf_filled = 1;
    else
        buf_copy_size = 0;

    if (SSLSNIFF_STAGE >= 4)
        rb_out(data, EVENT_SIZE(buf_copy_size));
    return 0;
}

SEC("uretprobe/SSL_read")
int BPF_URETPROBE(probe_SSL_read_exit) {
    return (SSL_exit(ctx, 0));
}

SEC("uretprobe/SSL_write")
int BPF_URETPROBE(probe_SSL_write_exit) {
    return (SSL_exit(ctx, 1));
}

SEC("uprobe/do_handshake")
int BPF_UPROBE(probe_SSL_do_handshake_enter, void *ssl) {
    if (SSLSNIFF_STAGE == 1)
        return 0;
    u64 pid_tgid = PID_TGID();
    u32 pid = pid_tgid >> 32;
    u32 tid = (u32)pid_tgid;
    u64 ts = KTIME();

    /* store arg info for later lookup */
    if (!SSLSNIFF_NO_HASH)
        bpf_map_update_elem(&start_ns, &tid, &ts, BPF_ANY);
    return 0;
}

SEC("uretprobe/do_handshake")
int BPF_URETPROBE(probe_SSL_do_handshake_exit) {
    if (SSLSNIFF_STAGE == 1)
        return 0;
    u32 zero = 0;
    u64 pid_tgid = PID_TGID();
    u32 pid = pid_tgid >> 32;
    u32 tid = (u32)pid_tgid;
    u32 uid = UID_GID();
    u64 ts = KTIME();
    int ret = 0;

    u64 dummy = 0;
    u64 *tsp = SSLSNIFF_NO_HASH ? &dummy : bpf_map_lookup_elem(&start_ns, &tid);
    if (tsp == 0)
        return 0;

    ret = PT_REGS_RC(ctx);
    if (ret <= 0)  // handshake failed
        return 0;

    struct probe_SSL_data_t *data = SSL_DATA();
    if (!data)
        return 0;

    data->timestamp_ns = ts;
    data->delta_ns = ts - *tsp;
    data->pid = pid;
    data->tid = tid;
    data->uid = uid;
    data->len = ret;
    data->buf_filled = 0;
    data->rw = 2;
    data->is_handshake = true;
    if (!SSLSNIFF_NO_META)
        bpf_get_current_comm(&data->comm, sizeof(data->comm));
    if (!SSLSNIFF_NO_HASH)
        bpf_map_delete_elem(&start_ns, &tid);

    if (SSLSNIFF_STAGE >= 4)
        rb_out(data, EVENT_SIZE(0));
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
