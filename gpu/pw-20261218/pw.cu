// pw.cu (RULES-pw.md): which blocking calls hold other threads' launches, and does a
// pre-wait at the driver level before them avoid it?
//   pw MODE    MODE = [own_][pre_legacy+|pre_ctx+|pre_event+]CALL
#include <cuda.h>
#include <cuda_runtime.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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
	std::string mode = argc > 1 ? argv[1] : "stream";
	std::string m = mode;
	bool own = false, nb = false;
	if (m.rfind("own_", 0) == 0) {
		own = true;
		m = m.substr(4);
	} else if (m.rfind("nb_", 0) == 0) {
		nb = true;
		m = m.substr(3);
	}
	std::string pre;
	auto plus = m.find('+');
	if (plus != std::string::npos) {
		pre = m.substr(0, plus);
		m = m.substr(plus + 1);
	}
	const std::string call = m;
	const int N = 500;
	CK(cudaFree(0));
	CUcontext ctx;
	CK(cuCtxGetCurrent(&ctx));
	int *sink;
	CK(cudaMalloc(&sink, 4));
	const size_t BYTES = 1 << 20;
	char *dbuf, *dbuf2, *pin;
	CK(cudaMalloc(&dbuf, BYTES));
	CK(cudaMalloc(&dbuf2, BYTES));
	CK(cudaMallocHost(&pin, BYTES));
	char *pinfree;
	CK(cudaMallocHost(&pinfree, BYTES));
	char *dfree;
	CK(cudaMalloc(&dfree, BYTES));
	std::vector<char> page(BYTES, 1);
	const int blocks = 7396, threads = 256;
	long long spin = 4000;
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
	}
	cudaStream_t app = 0;
	if (own)
		CK(cudaStreamCreate(&app));
	if (nb)
		CK(cudaStreamCreateWithFlags(&app, cudaStreamNonBlocking));
	int least, greatest;
	CK(cuCtxGetStreamPriorityRange(&least, &greatest));
	CUstream ps;
	CK(cuStreamCreateWithPriority(&ps, CU_STREAM_NON_BLOCKING, greatest));
	CUmodule mod;
	CUfunction tiny;
	CK(cuModuleLoadData(&mod, TINY_PTX));
	CK(cuModuleGetFunction(&tiny, mod, "tiny"));
	CUdeviceptr flag;
	CK(cuMemAlloc(&flag, 4));
	CUevent pev;
	CK(cuEventCreate(&pev, CU_EVENT_DISABLE_TIMING));
	CK(cudaDeviceSynchronize());
	double maxlaunch = 0;
	int probes = 0;
	const double t_start = now_ms();
	std::thread prober([&] {
		CK(cuCtxSetCurrent(ctx));
		for (int k = 0; k < 6; k++) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			double l1 = now_ms();
			void *args[] = { &flag };
			CK(cuLaunchKernel(tiny, 1, 1, 1, 32, 1, 1, 0, ps, args, nullptr));
			double l2 = now_ms();
			while (cuStreamQuery(ps) == CUDA_ERROR_NOT_READY)
				std::this_thread::sleep_for(std::chrono::microseconds(50));
			maxlaunch = std::max(maxlaunch, l2 - l1);
			probes++;
			printf("probe %d at +%.0f ms: launch call %.2f ms\n", k, l1 - t_start, l2 - l1);
			fflush(stdout);
		}
	});
	for (int i = 0; i < N; i++)
		work<<<blocks, threads, 0, app>>>(spin, sink);
	const double q1 = now_ms();
	if (pre == "pre_legacy") {
		CK(cuStreamSynchronize(CU_STREAM_LEGACY));
	} else if (pre == "pre_ctx") {
		CK(cuCtxSynchronize());
	} else if (pre == "pre_app") {
		CK(cuStreamSynchronize((CUstream)app));
	} else if (pre == "pre_event") {
		CK(cuEventRecord(pev, CU_STREAM_LEGACY));
		CK(cuEventSynchronize(pev));
	} else if (!pre.empty()) {
		fprintf(stderr, "unknown pre-wait %s\n", pre.c_str());
		return 2;
	}
	const double c0 = now_ms();
	if (call == "d2h")
		CK(cudaMemcpy(page.data(), dbuf, BYTES, cudaMemcpyDeviceToHost));
	else if (call == "d2h_pin")
		CK(cudaMemcpy(pin, dbuf, BYTES, cudaMemcpyDeviceToHost));
	else if (call == "h2d")
		CK(cudaMemcpy(dbuf, page.data(), BYTES, cudaMemcpyHostToDevice));
	else if (call == "h2d_pin")
		CK(cudaMemcpy(dbuf, pin, BYTES, cudaMemcpyHostToDevice));
	else if (call == "d2d")
		CK(cudaMemcpy(dbuf2, dbuf, BYTES, cudaMemcpyDeviceToDevice));
	else if (call == "memset")
		CK(cudaMemset(dbuf, 0, BYTES));
	else if (call == "async_d2h")
		CK(cudaMemcpyAsync(page.data(), dbuf, BYTES, cudaMemcpyDeviceToHost, 0));
	else if (call == "async_d2h_app")
		CK(cudaMemcpyAsync(page.data(), dbuf, BYTES, cudaMemcpyDeviceToHost, app));
	else if (call == "free")
		CK(cudaFree(dfree));
	else if (call == "malloc") {
		void *p;
		CK(cudaMalloc(&p, BYTES));
	} else if (call == "freehost")
		CK(cudaFreeHost(pinfree));
	else if (call == "drv_d2h")
		CK(cuMemcpyDtoH(page.data(), (CUdeviceptr)dbuf, BYTES));
	else if (call == "stream")
		CK(cudaStreamSynchronize(app));
	else {
		fprintf(stderr, "unknown call %s\n", call.c_str());
		return 2;
	}
	const double c1 = now_ms();
	// the call may have returned early: wait without holding launches, so the probes still run
	CK(cudaStreamSynchronize(app));
	CK(cuStreamSynchronize(CU_STREAM_LEGACY));
	const double q2 = now_ms();
	prober.join();
	printf("SUMMARY %s maxlaunch_ms %.2f probes %d pre_ms %.1f call_ms %.2f call_end_ms %.0f all_done_ms %.0f\n",
	       mode.c_str(), maxlaunch, probes, c0 - q1, c1 - c0, c1 - t_start, q2 - t_start);
	return 0;
}
