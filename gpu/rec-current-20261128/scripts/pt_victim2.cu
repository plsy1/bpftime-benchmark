// pt_victim: kernels with several exit sites for the map-model prototype's
// correctness checks. Prints the expected thread executions per kernel.
//   pt_kdiv:  lanes leave through predicated exits (inline PTX "@p exit;"),
//             data-dependent spins, a partial last block
//   pt_kflat: one exit, for graph replays
// usage: pt_victim LAUNCHES GRAPH_REPLAYS
// pt_victim2 (records, 2026-11-28): a copy with one more mode,
//   pt_victim2 2s K: pt_kspin (8 x 48 threads, each spinning about 50 us)
//   launched K times on each of two non-blocking streams, alternately; thread
//   0 of each launch records its start and end globaltimer; the overlap of the
//   two streams' launches is printed.
#include <cstdio>
#include <cstdlib>
#include <cuda_runtime.h>

#define CK(x)                                                                  \
	do {                                                                   \
		cudaError_t e_ = (x);                                          \
		if (e_ != cudaSuccess) {                                       \
			fprintf(stderr, "%s:%d %s\n", __FILE__, __LINE__,     \
				cudaGetErrorString(e_));                       \
			exit(2);                                               \
		}                                                              \
	} while (0)

__device__ __forceinline__ void exit_if(bool c)
{
	asm volatile("{\n\t.reg .pred p;\n\tsetp.ne.u32 p, %0, 0;\n\t@p exit;\n\t}"
		     ::"r"((unsigned)c));
}

extern "C" __global__ void pt_kdiv(unsigned *out, unsigned n, unsigned salt)
{
	unsigned tid = blockIdx.x * blockDim.x + threadIdx.x;
	unsigned lane = threadIdx.x & 31;
	if (tid >= n)
		return;
	unsigned v = tid * 2654435761u ^ salt;
	// lanes below a per-warp cut leave first
	exit_if(lane < ((v >> 7) & 15));
	// a lane-dependent spin
	for (unsigned i = 0; i < (lane & 7) * 16; i++)
		v = v * 1664525u + 1013904223u;
	exit_if((v & 3) == 0);
	if ((v >> 3) & 1) {
		out[tid] = v;
		return;
	}
	for (unsigned i = 0; i < (v & 63); i++)
		v ^= v << 13, v ^= v >> 17, v ^= v << 5;
	out[tid] = v;
}

extern "C" __global__ void pt_kflat(unsigned *out, unsigned n)
{
	unsigned tid = blockIdx.x * blockDim.x + threadIdx.x;
	if (tid < n)
		out[tid] += 1;
}

extern "C" __global__ void pt_kspin(unsigned *out, unsigned long long *stamps,
				    unsigned n, unsigned long long spin_ns)
{
	unsigned tid = blockIdx.x * blockDim.x + threadIdx.x;
	unsigned long long t0, t;
	asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t0));
	if (tid == 0)
		stamps[0] = t0;
	unsigned v = tid;
	do {
		v = v * 1664525u + 1013904223u;
		asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t));
	} while (t - t0 < spin_ns);
	if (tid < n)
		out[tid] = v;
	if (tid == 0)
		stamps[1] = t;
}

static int two_streams(int k)
{
	const unsigned n = 48 * 8, tpb = 48; // one block per SM: room for the other stream
	unsigned *out;
	unsigned long long *st_d, *st_h;
	CK(cudaMalloc(&out, sizeof(unsigned) * n));
	CK(cudaMalloc(&st_d, sizeof(unsigned long long) * 4 * k));
	CK(cudaMemset(st_d, 0, sizeof(unsigned long long) * 4 * k));
	cudaStream_t s[2];
	CK(cudaStreamCreateWithFlags(&s[0], cudaStreamNonBlocking));
	CK(cudaStreamCreateWithFlags(&s[1], cudaStreamNonBlocking));
	for (int i = 0; i < k; i++)
		for (int j = 0; j < 2; j++)
			pt_kspin<<<n / tpb, tpb, 0, s[j]>>>(out, st_d + 2 * (2 * i + j), n, 50000ull);
	CK(cudaDeviceSynchronize());
	CK(cudaGetLastError());
	st_h = (unsigned long long *)malloc(sizeof(unsigned long long) * 4 * k);
	CK(cudaMemcpy(st_h, st_d, sizeof(unsigned long long) * 4 * k, cudaMemcpyDeviceToHost));
	// overlap: for every launch of stream 0, the time any launch of stream 1 ran beside it
	unsigned long long overlap = 0, busy0 = 0;
	int pairs = 0;
	for (int i = 0; i < k; i++) {
		unsigned long long a0 = st_h[2 * (2 * i)], a1 = st_h[2 * (2 * i) + 1];
		busy0 += a1 - a0;
		for (int m = 0; m < k; m++) {
			unsigned long long b0 = st_h[2 * (2 * m + 1)], b1 = st_h[2 * (2 * m + 1) + 1];
			unsigned long long lo = a0 > b0 ? a0 : b0, hi = a1 < b1 ? a1 : b1;
			if (hi > lo) {
				overlap += hi - lo;
				pairs++;
			}
		}
	}
	printf("{\"pt_kspin\": {\"launches\": %d, \"threads_per_launch\": %u, \"thread_execs\": %llu, "
	       "\"overlapping_pairs\": %d, \"overlap_ns\": %llu, \"stream0_busy_ns\": %llu}}\n",
	       2 * k, n, (unsigned long long)2 * k * n, pairs, overlap, busy0);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == '2' && argv[1][1] == 's')
		return two_streams(argc > 2 ? atoi(argv[2]) : 256);
	int launches = argc > 1 ? atoi(argv[1]) : 10;
	int replays = argc > 2 ? atoi(argv[2]) : 100;
	const unsigned n_div = 100000;	// 391 blocks of 256, last partial
	const unsigned tpb_div = 256;
	const unsigned n_flat = 48 * 300; // blocks of 48: partial warps
	const unsigned tpb_flat = 48;
	unsigned *out;
	CK(cudaMalloc(&out, sizeof(unsigned) * n_div));
	cudaStream_t st;
	CK(cudaStreamCreateWithFlags(&st, cudaStreamNonBlocking));
	unsigned blocks_div = (n_div + tpb_div - 1) / tpb_div;
	for (int i = 0; i < launches; i++)
		pt_kdiv<<<blocks_div, tpb_div, 0, st>>>(out, n_div,
						       0x9e3779b9u * i);
	CK(cudaStreamSynchronize(st));
	// graph: two launches of pt_kflat per replay
	cudaGraph_t g;
	cudaGraphExec_t ge;
	CK(cudaStreamBeginCapture(st, cudaStreamCaptureModeGlobal));
	pt_kflat<<<n_flat / tpb_flat, tpb_flat, 0, st>>>(out, n_flat);
	pt_kflat<<<n_flat / tpb_flat, tpb_flat, 0, st>>>(out, n_flat);
	CK(cudaStreamEndCapture(st, &g));
	CK(cudaGraphInstantiate(&ge, g, 0));
	for (int i = 0; i < replays; i++)
		CK(cudaGraphLaunch(ge, st));
	CK(cudaStreamSynchronize(st));
	CK(cudaGetLastError());
	// capture stress (argv[3] loops): global-mode captures back to back,
	// while the agent's delivery thread launches and synchronizes; any
	// capture another thread invalidated is counted
	int loops = argc > 3 ? atoi(argv[3]) : 0, invalidated = 0, other = 0;
	for (int i = 0; i < loops; i++) {
		cudaGraph_t g2 = nullptr;
		cudaGraphExec_t ge2 = nullptr;
		CK(cudaStreamBeginCapture(st, cudaStreamCaptureModeGlobal));
		pt_kflat<<<n_flat / tpb_flat, tpb_flat, 0, st>>>(out, n_flat);
		pt_kflat<<<n_flat / tpb_flat, tpb_flat, 0, st>>>(out, n_flat);
		cudaError_t e = cudaStreamEndCapture(st, &g2);
		if (e == cudaErrorStreamCaptureInvalidated) {
			invalidated++;
			(void)cudaGetLastError();
			if (g2)
				cudaGraphDestroy(g2);
			continue;
		}
		if (e != cudaSuccess) {
			other++;
			(void)cudaGetLastError();
			continue;
		}
		CK(cudaGraphInstantiate(&ge2, g2, 0));
		CK(cudaGraphLaunch(ge2, st));
		CK(cudaStreamSynchronize(st));
		cudaGraphExecDestroy(ge2);
		cudaGraphDestroy(g2);
	}
	if (loops)
		fprintf(stderr, "capture stress: %d loops, %d invalidated, %d other errors\n",
			loops, invalidated, other);
	// every thread of the grid starts (blocks_div * tpb_div), those past n
	// leave at once; all of them run the entry and an exit
	printf("{\"pt_kdiv\": {\"launches\": %d, \"threads_per_launch\": %u, \"thread_execs\": %llu}, "
	       "\"pt_kflat\": {\"launches\": %d, \"threads_per_launch\": %u, \"thread_execs\": %llu}}\n",
	       launches, blocks_div * tpb_div,
	       (unsigned long long)launches * blocks_div * tpb_div,
	       2 * (replays + loops - invalidated - other), n_flat,
	       (unsigned long long)2 * (replays + loops - invalidated - other) *
		       n_flat);
	return 0;
}
