// The host interface's storage (gpu_maps_host.h).
#include "gpu_maps_host.h"

namespace
{
gpu_maps_host current{};
}

extern "C" void gpu_maps_set_host(const struct gpu_maps_host *host)
{
	current = host ? *host : gpu_maps_host{};
}

extern "C" const struct gpu_maps_host *gpu_maps_get_host(void)
{
	return &current;
}
