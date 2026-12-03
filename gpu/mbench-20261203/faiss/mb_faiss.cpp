// mb_faiss MODE NB NQ K ITERS [NLIST NPROBE]  (more benchmarks, 2026-12-03)
// A FAISS GPU search driver: random vectors (d = 128, fixed seed), an index built
// untimed, then ITERS searches of NQ queries for K neighbours, timed together.
// MODE flat: GpuIndexFlatL2 (L2 norms, cuBLAS GEMM, k-selection);
// MODE ivf: GpuIndexIVFFlat with NLIST lists (trained on the first 64*NLIST
// vectors), NPROBE lists per query (coarse quantizer, IVF scan, k-selection).
// search() returns its results to host memory, so the region ends synchronized.
// Prints "MB-METRIC ms=<region> qps=<queries per second>" and a checksum.
#include <faiss/gpu/GpuIndexFlat.h>
#include <faiss/gpu/GpuIndexIVFFlat.h>
#include <faiss/gpu/StandardGpuResources.h>
#include <sys/time.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

static double now_ms()
{
	struct timeval t;
	gettimeofday(&t, nullptr);
	return t.tv_sec * 1e3 + t.tv_usec / 1e3;
}

int main(int argc, char **argv)
{
	if (argc < 6) {
		fprintf(stderr, "usage: %s flat|ivf NB NQ K ITERS [NLIST NPROBE]\n", argv[0]);
		return 2;
	}
	const int d = 128;
	const bool ivf = !strcmp(argv[1], "ivf");
	const long nb = atol(argv[2]), nq = atol(argv[3]);
	const int k = atoi(argv[4]), iters = atoi(argv[5]);
	const int nlist = argc > 6 ? atoi(argv[6]) : 1024;
	const int nprobe = argc > 7 ? atoi(argv[7]) : 32;
	std::mt19937 rng(1534);
	std::uniform_real_distribution<float> u(0.f, 1.f);
	std::vector<float> xb((size_t)nb * d), xq((size_t)nq * d);
	for (auto &x : xb) x = u(rng);
	for (auto &x : xq) x = u(rng);
	faiss::gpu::StandardGpuResources res;
	// the Orin's memory is shared with the CPU: a smaller scratch area than FAISS's default
	const char *tm = getenv("MB_TEMP_MB");
	res.setTempMemory((size_t)(tm ? atol(tm) : 256) << 20);
	res.setPinnedMemory((size_t)64 << 20);
	std::unique_ptr<faiss::gpu::GpuIndex> index;
	if (ivf) {
		faiss::gpu::GpuIndexIVFFlatConfig cfg;
		auto *p = new faiss::gpu::GpuIndexIVFFlat(&res, d, nlist, faiss::METRIC_L2, cfg);
		long nt = std::min(nb, (long)nlist * 64);
		p->train(nt, xb.data());
		p->nprobe = nprobe;
		index.reset(p);
	} else {
		index.reset(new faiss::gpu::GpuIndexFlatL2(&res, d));
	}
	index->add(nb, xb.data());
	std::vector<float> dist((size_t)nq * k);
	std::vector<faiss::idx_t> lab((size_t)nq * k);
	index->search(nq, xq.data(), k, dist.data(), lab.data()); // warm-up, untimed
	printf("MB-PHASE warm-up done\n");
	fflush(stdout);
	double t0 = now_ms();
	for (int i = 0; i < iters; i++)
		index->search(nq, xq.data(), k, dist.data(), lab.data());
	double ms = now_ms() - t0;
	printf("MB-PHASE region done\n");
	fflush(stdout);
	double sum = 0;
	for (size_t i = 0; i < lab.size(); i++) sum += (double)lab[i] * 1e-6 + dist[i];
	printf("MB-METRIC ms=%f qps=%f\n", ms, (double)nq * iters / (ms / 1e3));
	printf("checksum %.6f\n", sum);
	return 0;
}
