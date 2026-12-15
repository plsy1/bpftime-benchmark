// libgpu_maps_emit_c.so (gpu_maps_c.h): the record stream's emitter and
// device functions for hosts other than bpftime. No CUDA.
#include "gpu_maps_c.h"
#include "gpu_maps_emit.hpp"
#include "recstream_ptx.h"
#include <cstdlib>
#include <cstring>

extern "C" char *gpu_maps_c_record_output(uint64_t base, uint64_t packed,
					  int fd, int n, int64_t size,
					  int ptr_ok, const char *ptr,
					  const char *ret, int *emitted)
{
	try {
		bpftime_gpu_maps::rec_stream_desc d{ fd, base, packed };
		bpftime_gpu_maps::record_outcome how;
		const std::string t = bpftime_gpu_maps::record_output(
			d, fd, n, (long long)size, ptr_ok != 0, ptr, ret, &how);
		if (emitted)
			*emitted = how == bpftime_gpu_maps::record_outcome::emitted;
		char *out = (char *)std::malloc(t.size() + 1);
		if (out)
			std::memcpy(out, t.c_str(), t.size() + 1);
		return out;
	} catch (...) {
		return nullptr;
	}
}

extern "C" void gpu_maps_c_free(char *text)
{
	std::free(text);
}

extern "C" const char *gpu_maps_c_recstream_ptx(void)
{
	return RECSTREAM_PTX;
}
