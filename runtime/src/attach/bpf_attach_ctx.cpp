/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2022, eunomia-bpf org
 * All rights reserved.
 */
#include "attach_private_data.hpp"
#include "base_attach_impl.hpp"
#if BPFTIME_HAVE_TRAP_UPROBE_ATTACH
#include "trap_uprobe_attach_impl.hpp"
#endif
#include "bpftime_shm.hpp"

#include "handler/link_handler.hpp"
#include "handler/map_handler.hpp"
#include "handler/prog_handler.hpp"
#include <cstring>
#include <string>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <map>
#include <set>
#include <cstdlib>
#include <memory>
#include <bpf_attach_ctx.hpp>
#include <bpftime_shm_internal.hpp>
#include <bpftime_prog.hpp>
#include "bpftime_config.hpp"
#include <spdlog/spdlog.h>
#include <handler/perf_event_handler.hpp>
#include <bpftime_helper_group.hpp>
#include <bpf_map/map_production_ab.hpp>
#include <handler/handler_manager.hpp>
#include <bpf_map/array_map_binding.hpp>
#include <bpftime_prog_cache.hpp>
#include <linux/bpf.h>
#include <optional>
#include <utility>
#include <algorithm>
#include <variant>
#include <sys/resource.h>
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
#include <cuda.h>
#include "nv_attach_private_data.hpp"
#endif
extern "C" uint64_t bpftime_set_retval(uint64_t value);
namespace bpftime
{

int load_prog_and_helpers(
	bpftime_prog *prog, const runtime_config &config,
	const bpftime_helper_info *map_lookup_override,
	const bpftime_helper_info *map_update_override,
	const std::map<int, bpftime_helper_info> *custom_helpers,
	const bpftime_helper_info *map_delete_override)
{
	if (int result = register_prog_helpers(prog, config, map_lookup_override,
					       map_update_override,
					       custom_helpers,
					       map_delete_override);
	    result < 0)
		return result;
	return prog->bpftime_prog_load(config.jit_enabled);
}

int register_prog_helpers(
	bpftime_prog *prog, const runtime_config &config,
	const bpftime_helper_info *map_lookup_override,
	const bpftime_helper_info *map_update_override,
	const std::map<int, bpftime_helper_info> *custom_helpers,
	const bpftime_helper_info *map_delete_override)
{
	bpftime_helper_group merged;
#if defined(__linux__)
	if (config.enable_kernel_helper_group) {
		merged.append(bpftime_helper_group::get_kernel_utils_helper_group());
	}
#endif
	if (config.enable_ufunc_helper_group) {
		merged.append(bpftime_helper_group::get_ufunc_helper_group());
	}
	if (config.enable_shm_maps_helper_group) {
		merged.append(bpftime_helper_group::get_shm_maps_helper_group());
	}
	if (int result = merged.add_helper_group_to_prog(prog, map_lookup_override,
		map_update_override, custom_helpers, map_delete_override); result < 0)
		return result;
	if (custom_helpers) {
		const auto ids = merged.get_helper_ids();
		for (const auto &[index, helper] : *custom_helpers) {
			if (std::find(ids.begin(), ids.end(), index) == ids.end()) {
				if (int result = prog->bpftime_prog_register_raw_helper(helper); result < 0)
					return result;
			}
		}
	}
	return 0;
}

// The kernel only passes these maps to perf output, ring buffer, tail call
// and stack id helpers, never to map lookup or update.
static bool map_type_without_lookup_or_update(bpf_map_type type)
{
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY:
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY:
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE:
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF:
		return true;
	default:
		return false;
	}
}

// Selects the map type whose typed helper serves helper_id, or none for the
// generic helper. Every typed helper re-checks the map type and otherwise
// takes the generic handler path, so this is only a performance choice.
// Direct map-value LDDWs (global data) are not helper arguments. Arrays next
// to exactly one hash kind select the hash helper: eligible array sites are
// inlined by the JIT, other array calls take the typed helper's fallback.
static std::optional<bpf_map_type>
typed_helper_map_type(const handler_manager *manager, const ebpf_inst *insns,
		      size_t insn_cnt, unsigned int helper_id)
{
	bool has_helper = false;
	bool array = false, percpu_array = false;
	bool hash = false, percpu_hash = false;
	for (std::size_t i = 0; i < insn_cnt; ++i) {
		const auto &insn = insns[i];
		if (insn.code == EBPF_OP_CALL &&
		    insn.imm == static_cast<int32_t>(helper_id))
			has_helper = true;
		if (insn.code != EBPF_OP_LDDW)
			continue;
		const auto src_reg = insn.src_reg;
		// LDDW occupies two instructions.
		if (i + 1 < insn_cnt)
			++i;
		if (src_reg != BPF_PSEUDO_MAP_FD)
			continue;
		const int fd = insn.imm;
		if (fd < 0 || static_cast<std::size_t>(fd) >= manager->size())
			return std::nullopt;
		const auto *map = std::get_if<bpf_map_handler>(
			&manager->get_handler(fd));
		if (map == nullptr)
			return std::nullopt;
		switch (map->type) {
		case bpf_map_type::BPF_MAP_TYPE_ARRAY:
			array = true;
			break;
		case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY:
			percpu_array = true;
			break;
		case bpf_map_type::BPF_MAP_TYPE_HASH:
			hash = true;
			break;
		case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH:
			percpu_hash = true;
			break;
		default:
			if (!map_type_without_lookup_or_update(map->type))
				return std::nullopt;
		}
	}
	if (!has_helper || (hash && percpu_hash))
		return std::nullopt;
	if (hash)
		return bpf_map_type::BPF_MAP_TYPE_HASH;
	if (percpu_hash)
		return bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH;
	if (array == percpu_array)
		return std::nullopt;
	return array ? bpf_map_type::BPF_MAP_TYPE_ARRAY :
		       bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY;
}

int bpf_attach_ctx::init_attach_ctx_from_handlers(const runtime_config &config)
{
	const handler_manager *manager =
		shm_holder.global_shared_memory.get_manager();
	if (!manager) {
		return -1;
	}
	return init_attach_ctx_from_handlers(manager, config);
}

// create a attach context and progs from handlers
int bpf_attach_ctx::init_attach_ctx_from_handlers(
	const handler_manager *manager, const runtime_config &config)
{
	std::lock_guard<std::mutex> lock(ctx_mutex);
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	// 1533 copies are made outside the binding guard: the seal waits up
	// to a second, and the guard is a robust mutex a death would break
	prepare_device_hash_copies(manager);
	prepare_record_streams(manager);
#endif
	// Keep handler variants and relocation metadata stable through the cold
	// loading/attach transaction. Standalone managers retain their old API.
	std::optional<map_binding_guard> binding_guard;
	auto memory = shm_holder.global_shared_memory.retain_mapping();
	if (manager && manager == shm_holder.global_shared_memory.get_manager())
		binding_guard.emplace(map_binding_mutex(*memory));
	for (int attempt = 0; attempt < 3; attempt++) {
		auto seq = shm_holder.global_shared_memory.read_stable_epoch_seq();
		if (seq == BPFTIME_EPOCH_SEQ_MISSING) {
			SPDLOG_WARN(
				"bpftime: shm epoch state missing; session tracking is disabled");
			seq = 0;
		}
		if (seq == BPFTIME_EPOCH_SEQ_UNSTABLE) {
			SPDLOG_INFO(
				"bpftime: shm epoch_seq is unstable before handler scan; retrying");
			usleep(50 * 1000);
			continue;
		}
		// Detect shm session switch and rebind.
		if (seq != last_epoch_seq_seen) {
			if (last_epoch_seq_seen != 0) {
				SPDLOG_INFO(
					"bpftime: shm session changed (epoch_seq {} -> {}), rebinding",
					(unsigned long long)last_epoch_seq_seen,
					(unsigned long long)seq);
			} else {
				SPDLOG_INFO("bpftime: shm epoch_seq = {}",
					    (unsigned long long)seq);
			}
			destroy_all_attach_links_unlocked();
			reset_instantiated_state_unlocked();
			last_epoch_seq_seen = seq;
		}
		const std::uint64_t epoch_before = last_epoch_seq_seen;
		for (int i = 0; i < (int)manager->size(); i++) {
			if (manager->is_allocated(i)) {
				std::set<int> stk;
				if (int err = instantiate_handler_at(
					    manager, i, stk, config, false);
				    err < 0) {
					SPDLOG_DEBUG(
						"Failed to instantiate handler {}",
						i);
					// Unable to instantiate handler may not be an
					// error. We can continue trying to instantiate
					// other handlers.
				}
			}
		}
		SPDLOG_DEBUG(
			"Main initializing for handlers done; initializing CUDA link handles");
		/// Initialize nvda links at the last time, because they require
		/// map_basic_info
		for (int i = 0; i < (int)manager->size(); i++) {
			if (manager->is_allocated(i)) {
				std::set<int> stk;
				if (int err = instantiate_handler_at(
					    manager, i, stk, config, true);
				    err < 0) {
					SPDLOG_DEBUG(
						"Failed to instantiate handler {}",
						i);
				}
			}
		}
		const std::uint64_t epoch_after =
			shm_holder.global_shared_memory.read_stable_epoch_seq();
		if (epoch_after == BPFTIME_EPOCH_SEQ_MISSING) {
			return 0;
		}
		if (epoch_after == BPFTIME_EPOCH_SEQ_UNSTABLE) {
			SPDLOG_INFO(
				"bpftime: shm epoch_seq is unstable after handler scan; retrying");
			destroy_all_attach_links_unlocked();
			reset_instantiated_state_unlocked();
			usleep(50 * 1000);
			continue;
		}
		if (epoch_after == epoch_before || epoch_after == last_epoch_seq_seen) {
			return 0;
		}
		SPDLOG_INFO(
			"bpftime: shm epoch_seq changed during handler scan ({} -> {}), retrying",
			(unsigned long long)epoch_before,
			(unsigned long long)epoch_after);
		destroy_all_attach_links_unlocked();
		reset_instantiated_state_unlocked();
		last_epoch_seq_seen = epoch_after;
	}
	return -EAGAIN;
}

bpf_attach_ctx::~bpf_attach_ctx()
{
	SPDLOG_INFO("Destructor: bpf_attach_ctx");
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	if (cuda_ctx) {
		stop_cuda_watcher_thread();
	}
#endif
}

// create a probe context
bpf_attach_ctx::bpf_attach_ctx()
{
	current_id = CURRENT_ID_OFFSET;
	SPDLOG_INFO("bpf_attach_ctx constructed");
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	if (auto ctx = cuda::create_cuda_context(); ctx) {
		cuda_ctx = std::move(*ctx);
		start_cuda_watcher_thread();
	} else {
		SPDLOG_WARN(
			"CUDA attach is disabled in this process; other probes run as usual");
	}
#endif
}

bpftime_prog *bpf_attach_ctx::find_instantiated_prog(int handler_id) const
{
	auto program = instantiated_progs.find(handler_id);
	return program == instantiated_progs.end() ? nullptr :
						    program->second.get();
}

int bpf_attach_ctx::instantiate_handler_at(const handler_manager *manager,
					   int id, std::set<int> &stk,
					   const runtime_config &config,
					   bool handle_nv_attach_impl)
{
	SPDLOG_DEBUG("Instantiating handler at {}", id);
	if (instantiated_handlers.contains(id)) {
		SPDLOG_DEBUG("Handler {} already instantiated", id);
		return 0;
	}
	if (stk.contains(id)) {
		SPDLOG_CRITICAL("Loop detected when instantiating handler {}",
				id);
		return -1;
	}
	stk.insert(id);
	auto &handler = manager->get_handler(id);
	if (std::holds_alternative<bpf_prog_handler>(handler)) {
		if (int err = instantiate_prog_handler_at(
			    manager, id, std::get<bpf_prog_handler>(handler),
			    config);
		    err < 0) {
			SPDLOG_ERROR(
				"Unable to instantiate bpf prog handler {}: {}",
				id, err);
			return err;
		}
	} else if (std::holds_alternative<bpf_perf_event_handler>(handler)) {
		if (int err = instantiate_perf_event_handler_at(
			    id, std::get<bpf_perf_event_handler>(handler));
		    err < 0) {
			SPDLOG_ERROR(
				"Unable to instantiate bpf perf event handler {}: {}",
				id, err);
			return err;
		}
	} else if (std::holds_alternative<bpf_link_handler>(handler)) {
		auto &link_handler = std::get<bpf_link_handler>(handler);
		if (int err = instantiate_handler_at(
			    manager, link_handler.prog_id, stk, config,
			    handle_nv_attach_impl);
		    err < 0) {
			SPDLOG_ERROR(
				"Unable to instantiate prog handler {} when instantiating link handler {}: {}",
				link_handler.prog_id, id, err);
			return err;
		}
		if (int err = instantiate_handler_at(
			    manager, link_handler.attach_target_id, stk, config,
			    handle_nv_attach_impl);
		    err < 0) {
			SPDLOG_ERROR(
				"Unable to instantiate perf event handler {} when instantiating link handler {}: {}",
				link_handler.attach_target_id, id, err);
			return err;
		}
		if (int err = instantiate_bpf_link_handler_at(
			    id, link_handler, handle_nv_attach_impl);
		    err < 0) {
			SPDLOG_DEBUG(
				"Unable to instantiate bpf link handler {}: {}",
				id, err);
			return err;
		}
	} else {
		SPDLOG_DEBUG("Instantiating type {}", handler.index());
	}
	stk.erase(id);

	SPDLOG_DEBUG("Instantiating done: {}", id);
	return 0;
}

void bpf_attach_ctx::register_attach_impl(
	std::initializer_list<int> &&attach_types,
	std::unique_ptr<attach::base_attach_impl> &&impl,
	std::function<std::unique_ptr<attach::attach_private_data>(
		const std::string_view &, int &)>
		private_data_creator)
{
	impl->register_custom_helpers([&](unsigned int idx, const char *name,
					  void *func) -> int {
		SPDLOG_INFO("Register attach-impl defined helper {}, index {}",
			    name, idx);
		this->helpers[idx] = bpftime_helper_info{ .index = idx,
							  .name = name,
							  .fn = func };
		return 0;
	});
	auto *impl_ptr = impl.get();
	attach_impl_holders.emplace_back(std::move(impl));
	for (auto ty : attach_types) {
		SPDLOG_DEBUG("Register attach type {} with attach impl {}", ty,
			     typeid(impl_ptr).name());
		attach_impls[ty] =
			std::make_pair(impl_ptr, private_data_creator);
	}
}
// The AOT object the syscall server compiled for the program, if it has one
// (bpftime_prog_cache.cpp). Trap-backend programs run in SIGTRAP, which AOT
// code is not prepared for (prepare_for_signal_execution); they compile.
static bool use_aot_cache(const bpf_prog_handler &handler,
			  const runtime_config &config)
{
#if BPFTIME_HAVE_TRAP_UPROBE_ATTACH
	(void)handler;
	(void)config;
	return false;
#else
	return config.jit_enabled && !handler.aot_insns.empty() &&
	       !handler.aot_key.empty() && aot_cache_enabled();
#endif
}

int register_prog_handler_helpers(
	const handler_manager *manager, const ebpf_inst *insns, size_t insn_cnt,
	bpftime_prog *prog, const runtime_config &config,
	const std::map<int, bpftime_helper_info> *custom_helpers)
{
	const bpftime_helper_info array_lookup{
		.index = BPF_FUNC_map_lookup_elem,
		.name = "bpf_map_lookup_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_array_map_lookup_elem_helper),
	};
	const bpftime_helper_info hash_lookup{
		.index = BPF_FUNC_map_lookup_elem,
		.name = "bpf_map_lookup_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_hash_map_lookup_elem_helper),
	};
	const bpftime_helper_info percpu_array_lookup{
		.index = BPF_FUNC_map_lookup_elem,
		.name = "bpf_map_lookup_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_percpu_array_map_lookup_elem_helper),
	};
	const bpftime_helper_info percpu_hash_lookup{
		.index = BPF_FUNC_map_lookup_elem,
		.name = "bpf_map_lookup_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_percpu_hash_map_lookup_elem_helper),
	};
	const bpftime_helper_info array_update{
		.index = BPF_FUNC_map_update_elem,
		.name = "bpf_map_update_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_array_map_update_elem_helper),
	};
	const bpftime_helper_info percpu_array_update{
		.index = BPF_FUNC_map_update_elem,
		.name = "bpf_map_update_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_percpu_array_map_update_elem_helper),
	};
	const bpftime_helper_info hash_update{
		.index = BPF_FUNC_map_update_elem,
		.name = "bpf_map_update_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_hash_map_update_elem_helper),
	};
	const bpftime_helper_info percpu_hash_update{
		.index = BPF_FUNC_map_update_elem,
		.name = "bpf_map_update_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_percpu_hash_map_update_elem_helper),
	};
	const bpftime_helper_info hash_delete{
		.index = BPF_FUNC_map_delete_elem,
		.name = "bpf_map_delete_elem",
		.fn = reinterpret_cast<void *>(
			bpftime_hash_map_delete_elem_helper),
	};
	const auto mode = get_map_production_ab_mode();
	const bpftime_helper_info *map_lookup_override = nullptr;
	const bpftime_helper_info *map_update_override = nullptr;
	const bpftime_helper_info *map_delete_override = nullptr;
	const auto lookup_type =
		mode == map_production_ab_mode::base ?
			typed_helper_map_type(manager, insns, insn_cnt,
					      BPF_FUNC_map_lookup_elem) :
			std::nullopt;
	const auto update_type =
		mode == map_production_ab_mode::base ?
			typed_helper_map_type(manager, insns, insn_cnt,
					      BPF_FUNC_map_update_elem) :
			std::nullopt;
	if (lookup_type == bpf_map_type::BPF_MAP_TYPE_ARRAY) {
		map_lookup_override = &array_lookup;
		SPDLOG_INFO(
			"Using specialized array lookup helper for program {}",
			prog->prog_name());
	} else if (lookup_type == bpf_map_type::BPF_MAP_TYPE_HASH) {
		map_lookup_override = &hash_lookup;
		SPDLOG_INFO(
			"Using specialized hash lookup helper for program {}",
			prog->prog_name());
	} else if (lookup_type == bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY) {
		map_lookup_override = &percpu_array_lookup;
		SPDLOG_INFO(
			"Using specialized per-CPU array lookup helper for program {}",
			prog->prog_name());
	} else if (lookup_type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH) {
		map_lookup_override = &percpu_hash_lookup;
		SPDLOG_INFO(
			"Using specialized per-CPU hash lookup helper for program {}",
			prog->prog_name());
	}
	if (update_type == bpf_map_type::BPF_MAP_TYPE_ARRAY) {
		map_update_override = &array_update;
		SPDLOG_INFO(
			"Using specialized array update helper for program {}",
			prog->prog_name());
	} else if (update_type == bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY) {
		map_update_override = &percpu_array_update;
		SPDLOG_INFO(
			"Using specialized per-CPU array update helper for program {}",
			prog->prog_name());
	} else if (update_type == bpf_map_type::BPF_MAP_TYPE_HASH) {
		map_update_override = &hash_update;
		SPDLOG_INFO(
			"Using specialized hash update helper for program {}",
			prog->prog_name());
	} else if (update_type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH) {
		map_update_override = &percpu_hash_update;
		SPDLOG_INFO(
			"Using specialized per-CPU hash update helper for program {}",
			prog->prog_name());
	}
	// Only hash maps have a typed delete helper; array delete is
	// unsupported and other kinds keep the generic helper.
	if (mode == map_production_ab_mode::base &&
	    typed_helper_map_type(manager, insns, insn_cnt,
				  BPF_FUNC_map_delete_elem) ==
		    bpf_map_type::BPF_MAP_TYPE_HASH) {
		map_delete_override = &hash_delete;
		SPDLOG_INFO(
			"Using specialized hash delete helper for program {}",
			prog->prog_name());
	}
	return register_prog_helpers(prog, config, map_lookup_override,
				     map_update_override, custom_helpers,
				     map_delete_override);
}

int bpf_attach_ctx::instantiate_prog_handler_at(const handler_manager *manager,
						int id,
						const bpf_prog_handler &handler,
						const runtime_config &config)
{
	const ebpf_inst *insns = handler.insns.data();
	size_t cnt = handler.insns.size();
	const char *name = handler.name.c_str();
	instantiated_progs[id] =
		std::make_unique<bpftime_prog>(insns, cnt, name);
	bpftime_prog *prog = instantiated_progs[id].get();
	int err = register_prog_handler_helpers(manager, insns, cnt, prog,
						config, &helpers);
	if (err >= 0) {
		if (use_aot_cache(handler, config))
			err = prog->bpftime_prog_load_cached(
				handler.aot_insns.data(), handler.aot_insns.size(),
				handler.aot_key.data(), handler.aot_key.size());
		else
			err = prog->bpftime_prog_load(config.jit_enabled);
	}
	if (err < 0) {
		SPDLOG_ERROR(
			"Failed to load program helpers for prog handler {}: {}",
			id, err);
		return err;
	}
	instantiated_handlers.insert(id);
	return 0;
}
int bpf_attach_ctx::instantiate_bpf_link_handler_at(
	int id, const bpf_link_handler &handler, bool handle_nv_attach_impl)
{
	SPDLOG_DEBUG(
		"Instantiating link handler: prog {} -> perf event {}, cookie {}",
		handler.prog_id, handler.attach_target_id,
		handler.attach_cookie.value_or(0));
	auto &[priv_data, attach_type] =
		instantiated_perf_events[handler.attach_target_id];
	attach::base_attach_impl *attach_impl;
	// Find what kind of attach type it is
	if (auto itr = attach_impls.find(attach_type);
	    itr != attach_impls.end()) {
		attach_impl = itr->second.first;
	} else {
		SPDLOG_ERROR("Attach type {} is not registered", attach_type);
		return -ENOTSUP;
	}
	auto prog = instantiated_progs.at(handler.prog_id).get();
	SPDLOG_DEBUG(
		"Instantiating bpf link {}, bpftime_prog->prog_name() = {}", id,
		prog->prog_name());
	int attach_id;
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	if (prog->is_cuda()) {
		SPDLOG_INFO(
			"Instantiating bpf link {} and the corresponding program {} is cuda program",
			id, prog->prog_name());
		if (!cuda_ctx) {
			SPDLOG_WARN(
				"CUDA context is not initialized; skipping CUDA attach for link {}",
				id);
			return -ENODEV;
		}
		if (handle_nv_attach_impl) {
			SPDLOG_INFO(
				"Handling link to CUDA program: {}, recording it..",
				id);
			auto &nv_attach_private_data =
				dynamic_cast<attach::nv_attach_private_data &>(
					*priv_data);
			nv_attach_private_data.program_name = prog->prog_name();
			nv_attach_private_data.comm_shared_mem =
				this->cuda_ctx->cuda_shared_mem_device_pointer;
			nv_attach_private_data.instructions = prog->get_insns();
			SPDLOG_INFO(
				"Loaded {} instructions (original) for cuda ebpf program",
				prog->get_insns().size());
			nv_attach_private_data.map_basic_info =
				this->create_map_basic_info(1024);
			nv_attach_private_data.devhash_live_header =
				[this](int fd, uint64_t base, uint32_t key) {
					return this->devhash_live_header(
						fd, base, key);
				};
			nv_attach_private_data.rec_wait_ctl = [this](int fd) {
				return this->rec_wait_ctl(fd);
			};
			attach_id =
				attach_impl->create_attach_with_ebpf_callback(
					[=](void *mem, size_t mem_size,
					    uint64_t *ret) -> int { return 0; },
					*priv_data, attach_type);
		} else {
			SPDLOG_INFO(
				"Skipping nv attach handler {} since we are not handling nv handles",
				id);
			return 0;
		}
	} else
#endif
	{
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
		if (auto p = dynamic_cast<attach::nv_attach_private_data *>(
			    priv_data.get());
		    p) {
			SPDLOG_ERROR(
				"A CUDA attach must be used with a CUDA program (program with name starts with `cuda__`), not {}",
				prog->prog_name());
			return -1;
		}
#endif
		auto cookie = handler.attach_cookie;
#if BPFTIME_HAVE_TRAP_UPROBE_ATTACH
		if (dynamic_cast<attach::trap::trap_attach_impl *>(attach_impl)) {
			if (int err = prog->prepare_for_signal_execution(); err < 0)
				return err;
		}
#endif
		attach_id = attach_impl->create_attach_with_ebpf_callback(
			[=](void *mem, size_t mem_size, uint64_t *ret) -> int {
				if (auto *ctx = attach::current_signal_callback)
					ctx->cookie = cookie;
				else
					current_thread_bpf_cookie = cookie;
				int err = prog->bpftime_prog_exec(
					(void *)mem, mem_size, ret);
				return err;
			},
			*priv_data, attach_type);
	}
	if (attach_id < 0) {
		// Since the agent might be attach to a unrelated
		// process Using LD_PRELOAD, it's not an error here.
		SPDLOG_DEBUG("Unable to instantiate bpf link handler {}: {}",
			     id, attach_id);
		return attach_id;
	}
	instantiated_attach_links[id] = std::make_pair(attach_id, attach_impl);
	instantiated_handlers.insert(id);
	return 0;
}
int bpf_attach_ctx::instantiate_perf_event_handler_at(
	int id, const bpf_perf_event_handler &perf_handler)
{
	SPDLOG_DEBUG("Instantiating perf event handler at {}, type {}", id,
		     (int)perf_handler.type);
	if (perf_handler.type == (int)bpf_event_type::PERF_TYPE_SOFTWARE) {
		SPDLOG_DEBUG(
			"Detected software perf event at {}, nothing need to do",
			id);
		return 0;
	}
	std::unique_ptr<attach::attach_private_data> priv_data;

	auto itr = attach_impls.find((int)perf_handler.type);
	if (itr == attach_impls.end()) {
		SPDLOG_ERROR(
			"Unable to lookup attach implementation of attach type {}",
			(int)perf_handler.type);
		return -ENOENT;
	}
	auto &[attach_impl, private_data_gen] = itr->second;
	if (perf_handler.type ==
		    (int)bpf_event_type::BPF_TYPE_UPROBE_OVERRIDE ||
	    perf_handler.type == (int)bpf_event_type::BPF_TYPE_UPROBE ||
	    perf_handler.type == (int)bpf_event_type::BPF_TYPE_URETPROBE ||
	    perf_handler.type == (int)bpf_event_type::BPF_TYPE_UREPLACE) {
		auto &uprobe_data =
			std::get<uprobe_perf_event_data>(perf_handler.data);
		std::string arg_str;
		arg_str += uprobe_data._module_name;
		arg_str += ':';
		arg_str += std::to_string(uprobe_data.offset);
		int err = 0;
		priv_data = private_data_gen(arg_str, err);
		if (err < 0) {
			SPDLOG_ERROR(
				"Unable to parse private data of uprobe perf handler {}, arg_str `{}`: {}",
				id, arg_str, err);
			return err;
		}
	} else if (perf_handler.type ==
		   (int)bpf_event_type::PERF_TYPE_TRACEPOINT) {
		auto &tracepoint_data =
			std::get<tracepoint_perf_event_data>(perf_handler.data);
		int err = 0;
		priv_data = private_data_gen(
			std::to_string(tracepoint_data.tracepoint_id), err);
		if (err < 0) {
			SPDLOG_ERROR(
				"Unable to parse private data of tracepoint perf handler {}, tp_id `{}`: {}",
				id, tracepoint_data.tracepoint_id, err);
			return err;
		}
	} else if (perf_handler.type == (int)bpf_event_type::BPF_TYPE_KPROBE ||
		   perf_handler.type ==
			   (int)bpf_event_type::BPF_TYPE_KRETPROBE) {
		auto &kprobe_data =
			std::get<kprobe_perf_event_data>(perf_handler.data);
		int err = 0;
		priv_data =
			private_data_gen(kprobe_data.func_name.c_str(), err);
		if (err < 0) {
			SPDLOG_ERROR(
				"Unable to parse private data of kprobe/kretprobe {}, func name {}, err = {}",
				id, kprobe_data.func_name, err);
			return err;
		}
		SPDLOG_DEBUG(
			"Created kprobe/kretprobe private data at id {}, string value {}",
			id, priv_data->to_string());
	} else {
		auto &custom_data =
			std::get<custom_perf_event_data>(perf_handler.data);
		int err = 0;
		priv_data = private_data_gen(
			std::string(custom_data.attach_argument), err);
		if (err < 0) {
			SPDLOG_ERROR(
				"Unable to parse private data of attach type {}, err={}, raw string={}",
				perf_handler.type, err,
				custom_data.attach_argument);
			return err;
		}
	}
	SPDLOG_DEBUG("Instantiated perf event handler {}", id);
	instantiated_handlers.insert(id);
	instantiated_perf_events[id] =
		std::make_pair(std::move(priv_data), (int)perf_handler.type);

	return 0;
}
int bpf_attach_ctx::destroy_instantiated_attach_link(int link_id)
{
	std::lock_guard<std::mutex> lock(ctx_mutex);
	return destroy_instantiated_attach_link_unlocked(link_id);
}

int bpf_attach_ctx::destroy_instantiated_attach_link_unlocked(int link_id)
{
	SPDLOG_DEBUG("Destroy attach link {}", link_id);
	if (auto itr = instantiated_attach_links.find(link_id);
	    itr != instantiated_attach_links.end()) {
		auto [attach_id, impl] = itr->second;
		if (impl == nullptr) {
			SPDLOG_INFO("Detach: Ignore attach with empty impl: {}",
				    link_id);
			return 0;
		}
		if (int err = impl->detach_by_id(attach_id); err < 0) {
			SPDLOG_ERROR(
				"Failed to detach attach link id {}, attach-specified id {}: {}",
				link_id, attach_id, err);
			return err;
		}
		instantiated_attach_links.erase(itr);
		return 0;
	} else {
		SPDLOG_ERROR("Unable to find instantiated attach link id {}",
			     link_id);
		return -ENOENT;
	}
}
int bpf_attach_ctx::destroy_all_attach_links()
{
	std::lock_guard<std::mutex> lock(ctx_mutex);
	return destroy_all_attach_links_unlocked();
}

int bpf_attach_ctx::destroy_all_attach_links_unlocked()
{
	// Avoid modifying along with iterating..
	std::vector<int> to_detach;
	for (const auto &[k, _] : instantiated_attach_links)
		to_detach.push_back(k);
	for (auto k : to_detach) {
		SPDLOG_DEBUG("Destroying attach link {}", k);
		if (int err = destroy_instantiated_attach_link_unlocked(k);
		    err < 0) {
			SPDLOG_ERROR("Unable to destroy attach link {}: {}", k,
				     err);
			return err;
		}
	}
	return 0;
}

void bpf_attach_ctx::reset_instantiated_state()
{
	std::lock_guard<std::mutex> lock(ctx_mutex);
	reset_instantiated_state_unlocked();
}

void bpf_attach_ctx::reset_instantiated_state_unlocked()
{
	instantiated_progs.clear();
	instantiated_attach_links.clear();
	instantiated_perf_events.clear();
	instantiated_handlers.clear();
	current_id = CURRENT_ID_OFFSET;
}

} // namespace bpftime
