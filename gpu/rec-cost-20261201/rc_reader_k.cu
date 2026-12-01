// RULES-rcost.md, L4 (2026-12-01): the reader's two kernels of the record-stream
// design (rec-design-20261129, SPEC 4.3-4.4), and a refill kernel that stands in
// for the writers (it commits n slots of a buffer, as the writers' W3/W4 would).
// Compiled to PTX (nvcc -ptx) and loaded by rc_reader.c with cuModuleLoadData.
// Slot = 3 words: commit word, two payload words (16-B records).
#include <stdint.h>

__device__ __forceinline__ uint64_t ld_acquire(const uint64_t *p)
{
	uint64_t v;
	asm volatile("ld.acquire.gpu.global.u64 %0, [%1];" : "=l"(v) : "l"(p) : "memory");
	return v;
}
__device__ __forceinline__ void st_release(uint64_t *p, uint64_t v)
{
	asm volatile("st.release.gpu.global.u64 [%0], %1;" ::"l"(p), "l"(v) : "memory");
}
__device__ __forceinline__ uint64_t exch_acq_rel(uint64_t *p, uint64_t v)
{
	uint64_t o;
	asm volatile("atom.acq_rel.gpu.global.exch.b64 %0, [%1], %2;" : "=l"(o) : "l"(p), "l"(v) : "memory");
	return o;
}
__device__ __forceinline__ uint64_t commit_word(uint64_t lap, uint64_t i)
{
	return (1ULL << 63) | ((lap & 15) << 44) | (2ULL << 32) | i;
}

// the writers' stand-in: n slots committed in lap `lap`
extern "C" __global__ void rc_refill(uint64_t *slots, uint32_t n, uint64_t lap)
{
	for (uint32_t i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += gridDim.x * blockDim.x) {
		uint64_t *s = slots + 3 * (uint64_t)i;
		s[1] = 0x0123456789abcdefULL ^ i;
		s[2] = 0x1122334455667788ULL ^ lap;
		st_release(s, commit_word(lap, i));
	}
}

// switch kernel: thread 0 seals the shard (one exchange that offers the other
// buffer, SPEC 4.3 row S); threads 1..64 sum the 32 lane words of one (row, SM)
// counter group into out[1..64]
extern "C" __global__ void rc_switch(uint64_t *word, const uint64_t *ctr, uint64_t *out, uint64_t newword)
{
	uint32_t t = threadIdx.x;
	if (t == 0) {
		out[0] = exch_acq_rel(word, newword);
	} else if (t <= 64) {
		uint64_t s = 0;
		const uint64_t *g = ctr + 32 * (uint64_t)(t - 1);
		for (int k = 0; k < 32; k++) {
			uint64_t v;
			asm volatile("ld.relaxed.gpu.global.u64 %0, [%1];" : "=l"(v) : "l"(g + k) : "memory");
			s += v;
		}
		out[t] = s;
	}
}

// scan kernel (SPEC 4.4): acquire each commit word below n; a commit of this lap
// and slot: copy the payload to staging, take the slot with a compare-and-swap to 0,
// count the take; anything else: tag 0, never wait
extern "C" __global__ void rc_scan(uint64_t *slots, uint32_t n, uint64_t lap, uint64_t *staging, unsigned long long *done)
{
	for (uint32_t i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += gridDim.x * blockDim.x) {
		uint64_t *s = slots + 3 * (uint64_t)i;
		uint64_t *o = staging + 3 * (uint64_t)i;
		uint64_t x = ld_acquire(s);
		if (x == commit_word(lap, i)) {
			o[1] = s[1];
			o[2] = s[2];
			unsigned long long y = atomicCAS((unsigned long long *)s, (unsigned long long)x, 0ULL);
			if (y == x) {
				o[0] = x;
				atomicAdd(done, 1ULL);
			} else {
				o[0] = 0;
			}
		} else {
			o[0] = 0;
		}
	}
}
