// dq.cu (RULES-dq.md): does a tiny kernel on a high-priority non-blocking stream get in while
// another thread has queued many kernels without synchronizing?
//   dq [legacy|own] [high|low] [eager|lazy] [short|long] [N]
#include <cuda.h>
#include <cuda_runtime.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

static double now_ms()
{
	return std::chrono::duration<double, std::milli>(
		       std::chrono::steady_clock::now().time_since_epoch())
		.count();
}

__global__ void work(long long spin, int *sink)
{
	long long t0 = clock64();
	while (clock64() - t0 < spin) {
	}
	if (threadIdx.x == 0 && t0 == 42)
		*sink = 1;
}

static const char *TINY_PTX = R"(
.version 8.0
.target sm_87
.address_size 64
.visible .entry tiny(.param .u64 p)
{
	.reg .b64 %rd<3>;
	.reg .b32 %r<2>;
	ld.param.u64 %rd1, [p];
	cvta.to.global.u64 %rd2, %rd1;
	mov.u32 %r1, 1;
	st.global.u32 [%rd2], %r1;
	ret;
}
)";

#define CK(x)                                                                  \
	do {                                                                   \
		auto e_ = (x);                                                 \
		if (e_ != 0) {                                                 \
			fprintf(stderr, "%s:%d %s -> %d\n", __FILE__,          \
				__LINE__, #x, (int)e_);                        \
			exit(1);                                               \
		}                                                              \
	} while (0)

int main(int argc, char **argv)
{
	const bool own = argc > 1 && !strcmp(argv[1], "own");
	const bool low = argc > 2 && !strcmp(argv[2], "low");
	const bool lazy = argc > 3 && !strcmp(argv[3], "lazy");
	const bool lng = argc > 4 && !strcmp(argv[4], "long");
	const int N = argc > 5 ? atoi(argv[5]) : 500;
	CK(cudaFree(0));
	CUcontext ctx;
	CK(cuCtxGetCurrent(&ctx));
	int *sink;
	CK(cudaMalloc(&sink, 4));
	// a grid like calculate_temp (many short blocks) or few long blocks
	const int blocks = lng ? 16 : 7396, threads = 256;
	// calibrate: one launch about 3.5 ms
	long long spin = lng ? 2000000 : 4000;
	for (int it = 0; it < 6; it++) {
		cudaEvent_t a, b;
		cudaEventCreate(&a);
		cudaEventCreate(&b);
		cudaEventRecord(a);
		work<<<blocks, threads>>>(spin, sink);
		cudaEventRecord(b);
		cudaEventSynchronize(b);
		float ms;
		cudaEventElapsedTime(&ms, a, b);
		spin = (long long)(spin * 3.5 / ms);
		if (it == 5)
			printf("calibrated: %.2f ms per launch before the last step, spin %lld\n", ms, spin);
	}
	cudaStream_t app = 0;
	if (own)
		CK(cudaStreamCreate(&app));
	int least, greatest;
	CK(cuCtxGetStreamPriorityRange(&least, &greatest));
	CUstream ps;
	CK(cuStreamCreateWithPriority(&ps, CU_STREAM_NON_BLOCKING, low ? least : greatest));
	CUmodule mod = nullptr;
	CUfunction tiny = nullptr;
	if (!lazy) {
		CK(cuModuleLoadData(&mod, TINY_PTX));
		CK(cuModuleGetFunction(&tiny, mod, "tiny"));
	}
	CUdeviceptr flag;
	CK(cuMemAlloc(&flag, 4));
	std::atomic<bool> done{ false };
	const double t_start = now_ms();
	std::thread prober([&] {
		CK(cuCtxSetCurrent(ctx));
		for (int k = 0; k < 6 && !done.load(); k++) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			double l0 = now_ms();
			if (!tiny) {
				CK(cuModuleLoadData(&mod, TINY_PTX));
				CK(cuModuleGetFunction(&tiny, mod, "tiny"));
			}
			double l1 = now_ms();
			void *args[] = { &flag };
			CK(cuLaunchKernel(tiny, 1, 1, 1, 32, 1, 1, 0, ps, args, nullptr));
			double l2 = now_ms();
			while (cuStreamQuery(ps) == CUDA_ERROR_NOT_READY)
				std::this_thread::sleep_for(std::chrono::microseconds(50));
			double l3 = now_ms();
			printf("probe %d at +%.0f ms: load %.2f ms, launch call %.2f ms, launch to done %.2f ms\n",
			       k, l0 - t_start, l1 - l0, l2 - l1, l3 - l2);
			fflush(stdout);
		}
	});
	double q0 = now_ms();
	for (int i = 0; i < N; i++)
		work<<<blocks, threads, 0, app>>>(spin, sink);
	double q1 = now_ms();
	// how the application waits: argv[6] stream (cudaStreamSynchronize), memcpy (a blocking
	// cudaMemcpy D2H on the legacy stream, as hotspot), device (cudaDeviceSynchronize),
	// event (cudaEventSynchronize on an event after the work)
	const char *how = argc > 6 ? argv[6] : "stream";
	if (!strcmp(how, "memcpy")) {
		static char host[4096];
		CK(cudaMemcpy(host, sink, 4, cudaMemcpyDeviceToHost));
	} else if (!strcmp(how, "device")) {
		CK(cudaDeviceSynchronize());
	} else if (!strcmp(how, "event")) {
		cudaEvent_t e;
		CK(cudaEventCreate(&e));
		CK(cudaEventRecord(e, app));
		CK(cudaEventSynchronize(e));
	} else {
		CK(cudaStreamSynchronize(app));
	}
	double q2 = now_ms();
	done.store(true);
	prober.join();
	printf("app: %d launches queued in %.0f ms, all done at +%.0f ms\n", N, q1 - q0, q2 - t_start);
	return 0;
}
