#ifndef _NV_ATTACH_PRIVATE_DATA_HPP
#define _NV_ATTACH_PRIVATE_DATA_HPP

#include "attach_private_data.hpp"
#include "nv_attach_impl.hpp"
#include <functional>
#include <variant>
#include <ebpf_inst.h>
#include <vector>
namespace bpftime
{
namespace attach
{
struct nv_attach_private_data final : public attach_private_data {
	std::variant<uintptr_t, std::string> code_addr_or_func_name;
	// Names of kernels to be patched when multi-stream is used
	std::vector<std::string> func_names;
	uintptr_t comm_shared_mem = 0;
	std::vector<MapBasicInfo> map_basic_info;
	// The live header of key in 1533 map fd's mirror when base is this
	// process's device copy of it, else 0 (plan step S5; set by the
	// runtime, read by the routing pass at patch time)
	std::function<uint64_t(int fd, uint64_t base, uint32_t key)>
		devhash_live_header;
	// The overflow channel of 1534 map fd in this process (its
	// wait-when-full mode), 0 when off or absent (set by the runtime, read
	// at patch time)
	std::function<uint64_t(int fd)> rec_wait_ctl;
	std::vector<ebpf_inst> instructions;
	std::string program_name;
	int initialize_from_string(const std::string_view &sv) override;
	std::string to_string() const override;
};

} // namespace attach
} // namespace bpftime

#endif
