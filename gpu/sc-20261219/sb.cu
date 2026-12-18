// sb: the record stream's scan alone (RULES-sb.md). sb S_BYTES R L LOAD(none|full)
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unistd.h>
#include <cuda.h>
#include <cuda_runtime.h>
#include "gpu_maps.cuh"
#include "gpu_maps_host.h"
#include "gpu_maps_c.h"
#define CK(x) do { cudaError_t e_ = (x); if (e_) { printf("%s: %s\n", #x, cudaGetErrorString(e_)); exit(2); } } while (0)
#define MAXW 36
__global__ void produce(uint64_t base, uint64_t geom, uint64_t r, uint64_t id0, int nw,
			unsigned long long *refused)
{
	const uint64_t i = (uint64_t)blockIdx.x * blockDim.x + threadIdx.x;
	if (i >= r) return;
	uint64_t rec[MAXW];
	rec[0] = id0 + i;
	for (int k = 1; k < nw; k++) rec[k] = (id0 + i) * 0x9e3779b97f4a7c15ull + k;
	if (gpu_maps_dev::record_output(base, geom, rec) != 0) atomicAdd(refused, 1ull);
}
__global__ void spin(uint64_t ns)
{
	uint64_t t0, t;
	asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t0));
	do { asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t)); } while (t - t0 < ns);
}
static std::atomic<uint64_t> syncs{ 0 };
static std::atomic<void (*)(void)> listener{ nullptr };
static void (*exit_fn)(void) = nullptr;
static void h_log(void *, int level, const char *, int, const char *text) { if (level >= 3) fprintf(stderr, "[gpu_maps %d] %s\n", level, text); }
static uint64_t h_syncs(void *) { return syncs.load(); }
static void h_listener(void *, void (*fn)(void)) { listener.store(fn); }
static void h_at_exit(void *, void (*fn)(void)) { exit_fn = fn; }
static uint64_t delivered = 0;
static int take(void *, const gpu_maps_c_batch *b) { delivered += b->count; return 0; }
int main(int argc, char **argv)
{
	if (argc < 5) { printf("sb S R L none|full\n"); return 2; }
	const int S = atoi(argv[1]); const uint64_t R = atoll(argv[2]); const int L = atoi(argv[3]);
	const bool load = std::string(argv[4]) == "full";
	const int nw = S / 8;
	CK(cudaFree(0));
	static gpu_maps_host h = {};
	h.log = h_log; h.app_sync_count = h_syncs; h.set_app_sync_listener = h_listener; h.at_exit = h_at_exit;
	gpu_maps_c_set_host(&h);
	uint64_t base = 0, packed = 0;
	gpu_maps_c_stream *st = gpu_maps_c_stream_open(S, 4194304, 1024, &base, &packed);
	if (!st) { printf("open failed\n"); return 1; }
	const uint64_t geom = gpu_maps_c_record_geom(packed, S);
	int sms = 0; CK(cudaDeviceGetAttribute(&sms, cudaDevAttrMultiProcessorCount, 0));
	int per_sm = 0; CK(cudaOccupancyMaxActiveBlocksPerMultiprocessor(&per_sm, spin, 256, 0));
	cudaStream_t ps, ls; CK(cudaStreamCreateWithFlags(&ps, cudaStreamNonBlocking)); CK(cudaStreamCreateWithFlags(&ls, cudaStreamNonBlocking));
	std::atomic<bool> stop{ false };
	std::thread consumer([&] { while (!stop.load()) { gpu_maps_c_stream_poll(st, take, nullptr, 0); usleep(10000); } });
	std::atomic<bool> lstop{ false };
	std::thread loader([&] { if (!load) return; CK(cudaSetDevice(0)); while (!lstop.load()) { spin<<<sms * per_sm, 256, 0, ls>>>(5000000); CK(cudaStreamSynchronize(ls)); } });
	unsigned long long *refused, refused_h = 0; CK(cudaMalloc(&refused, 8)); CK(cudaMemset(refused, 0, 8));
	usleep(20000);
	auto t0 = std::chrono::steady_clock::now();
	for (int l = 0; l < L; l++) {
		produce<<<(unsigned)((R + 127) / 128), 128, 0, ps>>>(base, geom, R, (uint64_t)l * R, nw, refused);
		CK(cudaStreamSynchronize(ps));
		syncs.fetch_add(1); if (auto fn = listener.load()) fn();
		usleep(getenv("SB_PAUSE_US") ? atoi(getenv("SB_PAUSE_US")) : 3000);
	}
	const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
	lstop.store(true); loader.join();
	if (exit_fn) exit_fn();
	stop.store(true); consumer.join();
	while (gpu_maps_c_stream_poll(st, take, nullptr, 0) > 0) {}
	CK(cudaMemcpy(&refused_h, refused, 8, cudaMemcpyDeviceToHost));
	printf("SB S %d R %lu L %d load %s E %lu slot %lu written %lu delivered %lu drops %lu refused %llu loop_s %.3f spin_grid %d\n",
	       S, R, L, argv[4], gpu_maps_c_stream_entries(st), gpu_maps_c_stream_slot_bytes(st), R * L, delivered,
	       gpu_maps_c_stream_status(st, GPU_MAPS_C_DROPS), refused_h, s, sms * per_sm);
	return 0;
}
