// mb_cutlass MODE ITERS [M N K | N H W C K]  (more benchmarks, 2026-12-03)
// Three CUTLASS 2.x device kernels, the configurations the CUTLASS profiler names
//   sgemm: cutlass_simt_sgemm_128x128_8x2_nn_align1 (SIMT, fp32, column-major A, B, C)
//   hgemm: cutlass_tensorop_h16816gemm_128x128_32x3_nn_align8 (tensor cores, fp16)
//   hconv: cutlass_tensorop_h16816fprop_optimized_128x128_32x3_nhwc_align8 (implicit
//          GEMM convolution forward, 3x3, padding 1, stride 1)
// (the profiler itself does not build on the board: its reference library needs
// 5.8 GB in ptxas). Operands filled once on the device, ITERS launches timed
// together, closed by cudaDeviceSynchronize. Prints "MB-METRIC ms=<region>".
#include <cutlass/cutlass.h>
#include <cutlass/gemm/device/gemm.h>
#include <cutlass/conv/kernel/default_conv2d_fprop.h>
#include <cutlass/conv/device/implicit_gemm_convolution.h>
#include <cutlass/epilogue/thread/linear_combination.h>
#include <cutlass/util/host_tensor.h>
#include <cutlass/util/reference/device/tensor_fill.h>
#include <sys/time.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using CM = cutlass::layout::ColumnMajor;
using SGemm = cutlass::gemm::device::Gemm<
	float, CM, float, CM, float, CM, float, cutlass::arch::OpClassSimt,
	cutlass::arch::Sm50, cutlass::gemm::GemmShape<128, 128, 8>,
	cutlass::gemm::GemmShape<32, 64, 8>, cutlass::gemm::GemmShape<1, 1, 1>,
	cutlass::epilogue::thread::LinearCombination<float, 1, float, float>,
	cutlass::gemm::threadblock::GemmIdentityThreadblockSwizzle<>, 2>;
using H = cutlass::half_t;
using HGemm = cutlass::gemm::device::Gemm<
	H, CM, H, CM, H, CM, H, cutlass::arch::OpClassTensorOp, cutlass::arch::Sm80,
	cutlass::gemm::GemmShape<128, 128, 32>, cutlass::gemm::GemmShape<64, 64, 32>,
	cutlass::gemm::GemmShape<16, 8, 16>,
	cutlass::epilogue::thread::LinearCombination<H, 8, H, H>,
	cutlass::gemm::threadblock::GemmIdentityThreadblockSwizzle<>, 3>;
using NHWC = cutlass::layout::TensorNHWC;
using ConvKernel = typename cutlass::conv::kernel::DefaultConv2dFprop<
	H, NHWC, H, NHWC, H, NHWC, H, cutlass::arch::OpClassTensorOp, cutlass::arch::Sm80,
	cutlass::gemm::GemmShape<128, 128, 32>, cutlass::gemm::GemmShape<64, 64, 32>,
	cutlass::gemm::GemmShape<16, 8, 16>,
	cutlass::epilogue::thread::LinearCombination<H, 8, H, H>,
	cutlass::gemm::threadblock::GemmIdentityThreadblockSwizzle<>, 3,
	cutlass::arch::OpMultiplyAdd, cutlass::conv::IteratorAlgorithm::kOptimized>::Kernel;
using HConv = cutlass::conv::device::ImplicitGemmConvolution<ConvKernel>;

static double now_ms()
{
	struct timeval t;
	gettimeofday(&t, nullptr);
	return t.tv_sec * 1e3 + t.tv_usec / 1e3;
}

#define CK(x)                                                                  \
	do {                                                                   \
		cutlass::Status s_ = (x);                                      \
		if (s_ != cutlass::Status::kSuccess) {                         \
			fprintf(stderr, "%s: %s\n", #x,                        \
				cutlass::cutlassGetStatusString(s_));          \
			return 1;                                              \
		}                                                              \
	} while (0)

template <typename G, typename T>
static int run_gemm(int iters, int m, int n, int k)
{
	cutlass::HostTensor<T, CM> A({m, k}), B({k, n}), C({m, n});
	cutlass::reference::device::TensorFillRandomUniform(A.device_view(), 1534, T(1), T(-1), 0);
	cutlass::reference::device::TensorFillRandomUniform(B.device_view(), 1535, T(1), T(-1), 0);
	cutlass::reference::device::TensorFill(C.device_view(), T(0));
	typename G::Arguments args({m, n, k}, A.device_ref(), B.device_ref(), C.device_ref(),
				   C.device_ref(), {T(1), T(0)});
	G op;
	CK(op.can_implement(args));
	CK(op.initialize(args, nullptr));
	CK(op()); // warm-up, untimed
	cudaDeviceSynchronize();
	double t0 = now_ms();
	for (int i = 0; i < iters; i++)
		CK(op());
	cudaError_t e = cudaDeviceSynchronize();
	double ms = now_ms() - t0;
	if (e != cudaSuccess || cudaGetLastError() != cudaSuccess) {
		fprintf(stderr, "CUDA error %s\n", cudaGetErrorString(e));
		return 1;
	}
	printf("MB-METRIC ms=%f tflops=%f\n", ms, 2.0 * m * n * k * iters / (ms * 1e9));
	return 0;
}

static int run_conv(int iters, int N, int Hh, int W, int C, int K)
{
	cutlass::conv::Conv2dProblemSize p({N, Hh, W, C}, {K, 3, 3, C}, {1, 1, 1, 1}, {1, 1},
					   {1, 1}, {N, Hh, W, K}, cutlass::conv::Mode::kCrossCorrelation, 1);
	cutlass::HostTensor<H, NHWC> x(p.activation_extent()), w(p.filter_extent()),
		y(p.output_extent());
	cutlass::reference::device::TensorFillRandomUniform(x.device_view(), 1534, H(1), H(-1), 0);
	cutlass::reference::device::TensorFillRandomUniform(w.device_view(), 1535, H(1), H(-1), 0);
	cutlass::reference::device::TensorFill(y.device_view(), H(0));
	typename HConv::Arguments args(p, x.device_ref(), w.device_ref(), y.device_ref(),
				       y.device_ref(), {H(1), H(0)});
	HConv op;
	CK(op.can_implement(args));
	CK(op.initialize(args, nullptr));
	CK(op());
	cudaDeviceSynchronize();
	double t0 = now_ms();
	for (int i = 0; i < iters; i++)
		CK(op());
	cudaError_t e = cudaDeviceSynchronize();
	double ms = now_ms() - t0;
	if (e != cudaSuccess || cudaGetLastError() != cudaSuccess) {
		fprintf(stderr, "CUDA error %s\n", cudaGetErrorString(e));
		return 1;
	}
	double fl = 2.0 * N * Hh * W * K * 9.0 * C * iters;
	printf("MB-METRIC ms=%f tflops=%f\n", ms, fl / (ms * 1e9));
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: %s sgemm|hgemm ITERS M N K | hconv ITERS N H W C K\n", argv[0]);
		return 2;
	}
	int it = atoi(argv[2]);
	auto a = [&](int i, int d) { return argc > i ? atoi(argv[i]) : d; };
	if (!strcmp(argv[1], "sgemm"))
		return run_gemm<SGemm, float>(it, a(3, 2048), a(4, 2048), a(5, 2048));
	if (!strcmp(argv[1], "hgemm"))
		return run_gemm<HGemm, H>(it, a(3, 4096), a(4, 4096), a(5, 4096));
	if (!strcmp(argv[1], "hconv"))
		return run_conv(it, a(3, 16), a(4, 56), a(5, 56), a(6, 128), a(7, 128));
	return 2;
}
