#include "gpu_maps.cuh"
#include <cstdio>
using namespace gpu_maps_dev;
__global__ void k0(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 3u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime sum-map lookup, map 0\n" "	.reg .pred 	%%bpsm_p0;\n" "	.reg .b32 	%%bpsm_k0, %%bpsm_s0, %%bpsm_l0;\n" "	.reg .b64 	%%bpsm_a0, %%bpsm_w0;\n" "	mov.u32 	%%bpsm_k0, %1;\n" "	setp.lt.u32 	%%bpsm_p0, %%bpsm_k0, 1;\n" "	mov.u32 	%%bpsm_s0, %%smid;\n" "	and.b32 	%%bpsm_s0, %%bpsm_s0, 7;\n" "	shl.b32 	%%bpsm_s0, %%bpsm_s0, 5;\n" "	mov.u32 	%%bpsm_l0, %%laneid;\n" "	or.b32 	%%bpsm_s0, %%bpsm_s0, %%bpsm_l0;\n" "	mad.lo.u32 	%%bpsm_k0, %%bpsm_k0, 256, %%bpsm_s0;\n" "	mul.wide.u32 	%%bpsm_a0, %%bpsm_k0, 8;\n" "	add.u64 	%%bpsm_a0, %%bpsm_a0, 139637976727552;\n" "	selp.b64 	%0, %%bpsm_a0, 0, %%bpsm_p0;\n" "} // bpftime sum-map lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = sum_slot(139637976727552ull, 8, 1ull, 256, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k1(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 18u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime sum-map lookup, map 0\n" "	.reg .pred 	%%bpsm_p1;\n" "	.reg .b32 	%%bpsm_k1, %%bpsm_s1, %%bpsm_l1;\n" "	.reg .b64 	%%bpsm_a1, %%bpsm_w1;\n" "	mov.u32 	%%bpsm_k1, %1;\n" "	setp.lt.u32 	%%bpsm_p1, %%bpsm_k1, 16;\n" "	mov.u32 	%%bpsm_s1, %%smid;\n" "	and.b32 	%%bpsm_s1, %%bpsm_s1, 7;\n" "	shl.b32 	%%bpsm_s1, %%bpsm_s1, 5;\n" "	mov.u32 	%%bpsm_l1, %%laneid;\n" "	or.b32 	%%bpsm_s1, %%bpsm_s1, %%bpsm_l1;\n" "	mad.lo.u32 	%%bpsm_k1, %%bpsm_k1, 256, %%bpsm_s1;\n" "	mul.wide.u32 	%%bpsm_a1, %%bpsm_k1, 8;\n" "	add.u64 	%%bpsm_a1, %%bpsm_a1, 139637976727552;\n" "	selp.b64 	%0, %%bpsm_a1, 0, %%bpsm_p1;\n" "} // bpftime sum-map lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = sum_slot(139637976727552ull, 8, 16ull, 256, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k2(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 1002u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime sum-map lookup, map 0\n" "	.reg .pred 	%%bpsm_p2;\n" "	.reg .b32 	%%bpsm_k2, %%bpsm_s2, %%bpsm_l2;\n" "	.reg .b64 	%%bpsm_a2, %%bpsm_w2;\n" "	mov.u32 	%%bpsm_k2, %1;\n" "	setp.lt.u32 	%%bpsm_p2, %%bpsm_k2, 1000;\n" "	mov.u32 	%%bpsm_s2, %%smid;\n" "	and.b32 	%%bpsm_s2, %%bpsm_s2, 0;\n" "	shl.b32 	%%bpsm_s2, %%bpsm_s2, 5;\n" "	mov.u32 	%%bpsm_l2, %%laneid;\n" "	or.b32 	%%bpsm_s2, %%bpsm_s2, %%bpsm_l2;\n" "	mad.lo.u32 	%%bpsm_k2, %%bpsm_k2, 32, %%bpsm_s2;\n" "	mul.wide.u32 	%%bpsm_a2, %%bpsm_k2, 8;\n" "	add.u64 	%%bpsm_a2, %%bpsm_a2, 139637976727552;\n" "	selp.b64 	%0, %%bpsm_a2, 0, %%bpsm_p2;\n" "} // bpftime sum-map lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = sum_slot(139637976727552ull, 8, 1000ull, 32, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k3(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 302u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime sum-map lookup, map 0\n" "	.reg .pred 	%%bpsm_p3;\n" "	.reg .b32 	%%bpsm_k3, %%bpsm_s3, %%bpsm_l3;\n" "	.reg .b64 	%%bpsm_a3, %%bpsm_w3;\n" "	mov.u32 	%%bpsm_k3, %1;\n" "	setp.lt.u32 	%%bpsm_p3, %%bpsm_k3, 300;\n" "	mov.u32 	%%bpsm_s3, %%smid;\n" "	and.b32 	%%bpsm_s3, %%bpsm_s3, 31;\n" "	shl.b32 	%%bpsm_s3, %%bpsm_s3, 5;\n" "	mov.u32 	%%bpsm_l3, %%laneid;\n" "	or.b32 	%%bpsm_s3, %%bpsm_s3, %%bpsm_l3;\n" "	mad.lo.u32 	%%bpsm_k3, %%bpsm_k3, 1024, %%bpsm_s3;\n" "	mul.wide.u32 	%%bpsm_a3, %%bpsm_k3, 16;\n" "	add.u64 	%%bpsm_a3, %%bpsm_a3, 139637976727552;\n" "	selp.b64 	%0, %%bpsm_a3, 0, %%bpsm_p3;\n" "} // bpftime sum-map lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = sum_slot(139637976727552ull, 16, 300ull, 1024, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k4(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = (t * 2654435761u) % 8388610u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime sum-map lookup, map 0\n" "	.reg .pred 	%%bpsm_p4;\n" "	.reg .b32 	%%bpsm_k4, %%bpsm_s4, %%bpsm_l4;\n" "	.reg .b64 	%%bpsm_a4, %%bpsm_w4;\n" "	mov.u32 	%%bpsm_k4, %1;\n" "	setp.lt.u32 	%%bpsm_p4, %%bpsm_k4, 8388608;\n" "	mov.u32 	%%bpsm_s4, %%smid;\n" "	and.b32 	%%bpsm_s4, %%bpsm_s4, 31;\n" "	shl.b32 	%%bpsm_s4, %%bpsm_s4, 5;\n" "	mov.u32 	%%bpsm_l4, %%laneid;\n" "	or.b32 	%%bpsm_s4, %%bpsm_s4, %%bpsm_l4;\n" "	mul.wide.u32 	%%bpsm_a4, %%bpsm_k4, 1024;\n" "	cvt.u64.u32 	%%bpsm_w4, %%bpsm_s4;\n" "	add.u64 	%%bpsm_a4, %%bpsm_a4, %%bpsm_w4;\n" "	mul.lo.u64 	%%bpsm_a4, %%bpsm_a4, 8;\n" "	add.u64 	%%bpsm_a4, %%bpsm_a4, 139637976727552;\n" "	selp.b64 	%0, %%bpsm_a4, 0, %%bpsm_p4;\n" "} // bpftime sum-map lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = sum_slot(139637976727552ull, 8, 8388608ull, 1024, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k5(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 3u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime device-array lookup, map 0\n" "	.reg .pred 	%%bpda5_p<2>;\n" "	.reg .b32 	%%bpda5_r<6>;\n" "	.reg .b64 	%%bpda5_a<3>;\n" "	mov.u32 	%%bpda5_r0, %1;\n" "	setp.lt.u32 	%%bpda5_p0, %%bpda5_r0, 1;\n" "	mov.u32 	%%bpda5_r1, %%tid.z;\n" "	mov.u32 	%%bpda5_r2, %%ntid.y;\n" "	mov.u32 	%%bpda5_r3, %%tid.y;\n" "	mad.lo.u32 	%%bpda5_r1, %%bpda5_r1, %%bpda5_r2, %%bpda5_r3;\n" "	mov.u32 	%%bpda5_r3, %%ntid.x;\n" "	mov.u32 	%%bpda5_r4, %%tid.x;\n" "	mad.lo.u32 	%%bpda5_r1, %%bpda5_r1, %%bpda5_r3, %%bpda5_r4;\n" "	mul.lo.u32 	%%bpda5_r2, %%bpda5_r3, %%bpda5_r2;\n" "	mov.u32 	%%bpda5_r3, %%ntid.z;\n" "	mul.lo.u32 	%%bpda5_r2, %%bpda5_r2, %%bpda5_r3;\n" "	mov.u32 	%%bpda5_r3, %%ctaid.z;\n" "	mov.u32 	%%bpda5_r4, %%nctaid.y;\n" "	mov.u32 	%%bpda5_r5, %%ctaid.y;\n" "	mad.lo.u32 	%%bpda5_r3, %%bpda5_r3, %%bpda5_r4, %%bpda5_r5;\n" "	mov.u32 	%%bpda5_r4, %%nctaid.x;\n" "	mul.wide.u32 	%%bpda5_a0, %%bpda5_r3, %%bpda5_r4;\n" "	mov.u32 	%%bpda5_r5, %%ctaid.x;\n" "	cvt.u64.u32 	%%bpda5_a1, %%bpda5_r5;\n" "	add.u64 	%%bpda5_a0, %%bpda5_a0, %%bpda5_a1;\n" "	cvt.u64.u32 	%%bpda5_a1, %%bpda5_r2;\n" "	cvt.u64.u32 	%%bpda5_a2, %%bpda5_r1;\n" "	mad.lo.u64 	%%bpda5_a0, %%bpda5_a0, %%bpda5_a1, %%bpda5_a2;\n" "	setp.lt.and.u64 	%%bpda5_p1, %%bpda5_a0, 16384, %%bpda5_p0;\n" "	cvt.u64.u32 	%%bpda5_a1, %%bpda5_r0;\n" "	mul.lo.u64 	%%bpda5_a1, %%bpda5_a1, 16384;\n" "	add.u64 	%%bpda5_a1, %%bpda5_a1, %%bpda5_a0;\n" "	mul.lo.u64 	%%bpda5_a1, %%bpda5_a1, 8;\n" "	add.u64 	%%bpda5_a1, %%bpda5_a1, 139637976727552;\n" "	selp.b64 	%0, %%bpda5_a1, 0, %%bpda5_p1;\n" "} // bpftime device-array lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = array_slot(139637976727552ull, 8, 1ull, 16384ull, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k6(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 6u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime device-array lookup, map 0\n" "	.reg .pred 	%%bpda6_p<2>;\n" "	.reg .b32 	%%bpda6_r<6>;\n" "	.reg .b64 	%%bpda6_a<3>;\n" "	mov.u32 	%%bpda6_r0, %1;\n" "	setp.lt.u32 	%%bpda6_p0, %%bpda6_r0, 4;\n" "	mov.u32 	%%bpda6_r1, %%tid.z;\n" "	mov.u32 	%%bpda6_r2, %%ntid.y;\n" "	mov.u32 	%%bpda6_r3, %%tid.y;\n" "	mad.lo.u32 	%%bpda6_r1, %%bpda6_r1, %%bpda6_r2, %%bpda6_r3;\n" "	mov.u32 	%%bpda6_r3, %%ntid.x;\n" "	mov.u32 	%%bpda6_r4, %%tid.x;\n" "	mad.lo.u32 	%%bpda6_r1, %%bpda6_r1, %%bpda6_r3, %%bpda6_r4;\n" "	mul.lo.u32 	%%bpda6_r2, %%bpda6_r3, %%bpda6_r2;\n" "	mov.u32 	%%bpda6_r3, %%ntid.z;\n" "	mul.lo.u32 	%%bpda6_r2, %%bpda6_r2, %%bpda6_r3;\n" "	mov.u32 	%%bpda6_r3, %%ctaid.z;\n" "	mov.u32 	%%bpda6_r4, %%nctaid.y;\n" "	mov.u32 	%%bpda6_r5, %%ctaid.y;\n" "	mad.lo.u32 	%%bpda6_r3, %%bpda6_r3, %%bpda6_r4, %%bpda6_r5;\n" "	mov.u32 	%%bpda6_r4, %%nctaid.x;\n" "	mul.wide.u32 	%%bpda6_a0, %%bpda6_r3, %%bpda6_r4;\n" "	mov.u32 	%%bpda6_r5, %%ctaid.x;\n" "	cvt.u64.u32 	%%bpda6_a1, %%bpda6_r5;\n" "	add.u64 	%%bpda6_a0, %%bpda6_a0, %%bpda6_a1;\n" "	cvt.u64.u32 	%%bpda6_a1, %%bpda6_r2;\n" "	cvt.u64.u32 	%%bpda6_a2, %%bpda6_r1;\n" "	mad.lo.u64 	%%bpda6_a0, %%bpda6_a0, %%bpda6_a1, %%bpda6_a2;\n" "	setp.lt.and.u64 	%%bpda6_p1, %%bpda6_a0, 61440, %%bpda6_p0;\n" "	cvt.u64.u32 	%%bpda6_a1, %%bpda6_r0;\n" "	mul.lo.u64 	%%bpda6_a1, %%bpda6_a1, 61440;\n" "	add.u64 	%%bpda6_a1, %%bpda6_a1, %%bpda6_a0;\n" "	mul.lo.u64 	%%bpda6_a1, %%bpda6_a1, 8;\n" "	add.u64 	%%bpda6_a1, %%bpda6_a1, 139637976727552;\n" "	selp.b64 	%0, %%bpda6_a1, 0, %%bpda6_p1;\n" "} // bpftime device-array lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = array_slot(139637976727552ull, 8, 4ull, 61440ull, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
__global__ void k7(unsigned long long *bad, unsigned long long *n) {
  const unsigned t = (threadIdx.z * blockDim.y + threadIdx.y) * blockDim.x + threadIdx.x + 977u * (blockIdx.x + 3u * blockIdx.y + 11u * blockIdx.z);
  const unsigned key = t % 5u;
  unsigned long long a = 0;
  asm volatile("{ // bpftime device-array lookup, map 0\n" "	.reg .pred 	%%bpda7_p<2>;\n" "	.reg .b32 	%%bpda7_r<6>;\n" "	.reg .b64 	%%bpda7_a<3>;\n" "	mov.u32 	%%bpda7_r0, %1;\n" "	setp.lt.u32 	%%bpda7_p0, %%bpda7_r0, 3;\n" "	mov.u32 	%%bpda7_r1, %%tid.z;\n" "	mov.u32 	%%bpda7_r2, %%ntid.y;\n" "	mov.u32 	%%bpda7_r3, %%tid.y;\n" "	mad.lo.u32 	%%bpda7_r1, %%bpda7_r1, %%bpda7_r2, %%bpda7_r3;\n" "	mov.u32 	%%bpda7_r3, %%ntid.x;\n" "	mov.u32 	%%bpda7_r4, %%tid.x;\n" "	mad.lo.u32 	%%bpda7_r1, %%bpda7_r1, %%bpda7_r3, %%bpda7_r4;\n" "	mul.lo.u32 	%%bpda7_r2, %%bpda7_r3, %%bpda7_r2;\n" "	mov.u32 	%%bpda7_r3, %%ntid.z;\n" "	mul.lo.u32 	%%bpda7_r2, %%bpda7_r2, %%bpda7_r3;\n" "	mov.u32 	%%bpda7_r3, %%ctaid.z;\n" "	mov.u32 	%%bpda7_r4, %%nctaid.y;\n" "	mov.u32 	%%bpda7_r5, %%ctaid.y;\n" "	mad.lo.u32 	%%bpda7_r3, %%bpda7_r3, %%bpda7_r4, %%bpda7_r5;\n" "	mov.u32 	%%bpda7_r4, %%nctaid.x;\n" "	mul.wide.u32 	%%bpda7_a0, %%bpda7_r3, %%bpda7_r4;\n" "	mov.u32 	%%bpda7_r5, %%ctaid.x;\n" "	cvt.u64.u32 	%%bpda7_a1, %%bpda7_r5;\n" "	add.u64 	%%bpda7_a0, %%bpda7_a0, %%bpda7_a1;\n" "	cvt.u64.u32 	%%bpda7_a1, %%bpda7_r2;\n" "	cvt.u64.u32 	%%bpda7_a2, %%bpda7_r1;\n" "	mad.lo.u64 	%%bpda7_a0, %%bpda7_a0, %%bpda7_a1, %%bpda7_a2;\n" "	setp.lt.and.u64 	%%bpda7_p1, %%bpda7_a0, 1000, %%bpda7_p0;\n" "	cvt.u64.u32 	%%bpda7_a1, %%bpda7_r0;\n" "	mul.lo.u64 	%%bpda7_a1, %%bpda7_a1, 1000;\n" "	add.u64 	%%bpda7_a1, %%bpda7_a1, %%bpda7_a0;\n" "	mul.lo.u64 	%%bpda7_a1, %%bpda7_a1, 16;\n" "	add.u64 	%%bpda7_a1, %%bpda7_a1, 139637976727552;\n" "	selp.b64 	%0, %%bpda7_a1, 0, %%bpda7_p1;\n" "} // bpftime device-array lookup\n" : "=l"(a) : "r"(key));
  const unsigned long long c = array_slot(139637976727552ull, 16, 3ull, 1000ull, key);
  atomicAdd(n, 1ull); if (a != c) atomicAdd(bad, 1ull);
}
int main() { unsigned long long *d; cudaMalloc(&d, 16); int fail = 0;
  cudaMemset(d, 0, 16); k0<<<dim3(64,1,1), dim3(256,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 0 sum: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k1<<<dim3(40,3,1), dim3(128,2,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 1 sum: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k2<<<dim3(16,1,2), dim3(64,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 2 sum: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k3<<<dim3(30,1,1), dim3(96,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 3 sum: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k4<<<dim3(8,1,1), dim3(256,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 4 sum: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k5<<<dim3(64,1,1), dim3(256,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 5 array: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k6<<<dim3(40,3,2), dim3(32,2,2)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 6 array: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaMemset(d, 0, 16); k7<<<dim3(16,2,1), dim3(64,1,1)>>>(d, d + 1);
  { unsigned long long h[2]; cudaMemcpy(h, d, 16, cudaMemcpyDeviceToHost); printf("case 7 array: %llu threads, %llu differ\n", h[1], h[0]); if (h[0] || !h[1]) fail = 1; }
  cudaError_t e = cudaGetLastError(); if (e) { printf("%s\n", cudaGetErrorString(e)); fail = 1; }
  printf(fail ? "FAIL\n" : "PASS\n"); return fail; }
