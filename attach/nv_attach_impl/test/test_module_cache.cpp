#include "catch2/catch_test_macros.hpp"
#include "nv_module_cache.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace bpftime::attach;

namespace
{
// A fresh cache directory under the test's temporary directory.
struct scratch_dir {
	std::string path;
	scratch_dir()
	{
		char t[] = "/tmp/bpftime-module-cache-test.XXXXXX";
		REQUIRE(mkdtemp(t) != nullptr);
		path = t;
	}
	~scratch_dir()
	{
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};

module_cache::config cfg_in(const std::string &dir, uint64_t max_bytes = 1 << 20)
{
	module_cache::config c;
	c.enabled = true;
	c.dir = dir;
	c.max_bytes = max_bytes;
	return c;
}

std::vector<uint8_t> payload(size_t n = 4096)
{
	std::vector<uint8_t> v(n);
	for (size_t i = 0; i < n; i++)
		v[i] = (uint8_t)(i * 7 + 3);
	return v;
}

const std::string KEY = module_cache::key(".version 9.2\n", "sm_87",
					  { "--gpu-name=sm_87", "-O3" }, 13, 2,
					  "lib 1 2");
} // namespace

TEST_CASE("Module cache stores and returns an entry", "[module-cache]")
{
	scratch_dir s;
	auto c = cfg_in(s.path + "/cuda-modules");
	REQUIRE_FALSE(module_cache::lookup(c, KEY).has_value());
	REQUIRE(module_cache::store(c, KEY, payload()));
	struct stat st;
	REQUIRE(stat(c.dir.c_str(), &st) == 0);
	REQUIRE((st.st_mode & 0777) == 0700); // created closed to others
	auto got = module_cache::lookup(c, KEY);
	REQUIRE(got.has_value());
	REQUIRE(*got == payload());
	// no temporary file left beside the entry
	size_t files = 0;
	for (auto &e : std::filesystem::directory_iterator(c.dir)) {
		(void)e;
		files++;
	}
	REQUIRE(files == 1);
}

TEST_CASE("Module cache ignores a corrupted or truncated entry",
	  "[module-cache]")
{
	scratch_dir s;
	auto c = cfg_in(s.path);
	REQUIRE(module_cache::store(c, KEY, payload()));
	const std::string path = s.path + "/" + KEY + ".cubin";
	{
		std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
		f.seekp(100);
		char b = 0;
		f.read(&b, 1);
		f.seekp(100);
		b ^= 1;
		f.write(&b, 1);
	}
	REQUIRE_FALSE(module_cache::lookup(c, KEY).has_value());
	REQUIRE(module_cache::store(c, KEY, payload()));
	REQUIRE(module_cache::lookup(c, KEY).has_value()); // rewritten
	REQUIRE(truncate(path.c_str(), 1000) == 0);
	REQUIRE_FALSE(module_cache::lookup(c, KEY).has_value());
}

TEST_CASE("Module cache ignores what others may write", "[module-cache]")
{
	scratch_dir s;
	auto c = cfg_in(s.path);
	REQUIRE(module_cache::store(c, KEY, payload()));
	const std::string path = s.path + "/" + KEY + ".cubin";
	REQUIRE(chmod(path.c_str(), 0664) == 0); // group-writable entry
	REQUIRE_FALSE(module_cache::lookup(c, KEY).has_value());
	REQUIRE(chmod(path.c_str(), 0600) == 0);
	REQUIRE(module_cache::lookup(c, KEY).has_value());
	REQUIRE(chmod(s.path.c_str(), 0777) == 0); // a directory open to all
	REQUIRE_FALSE(module_cache::lookup(c, KEY).has_value());
	REQUIRE_FALSE(module_cache::store(c, KEY, payload()));
	REQUIRE(chmod(s.path.c_str(), 0700) == 0);
}

TEST_CASE("Module cache does not follow a symlinked entry", "[module-cache]")
{
	scratch_dir s;
	auto c = cfg_in(s.path + "/a");
	REQUIRE(module_cache::store(c, KEY, payload()));
	auto d = cfg_in(s.path + "/b");
	REQUIRE(mkdir(d.dir.c_str(), 0700) == 0);
	REQUIRE(symlink((c.dir + "/" + KEY + ".cubin").c_str(),
			(d.dir + "/" + KEY + ".cubin").c_str()) == 0);
	REQUIRE_FALSE(module_cache::lookup(d, KEY).has_value());
	// nor a symlinked directory
	auto e = cfg_in(s.path + "/c");
	REQUIRE(symlink(c.dir.c_str(), e.dir.c_str()) == 0);
	REQUIRE_FALSE(module_cache::lookup(e, KEY).has_value());
}

TEST_CASE("Module cache is off with BPFTIME_CUDA_MODULE_CACHE=0",
	  "[module-cache]")
{
	const char *old = getenv("BPFTIME_CUDA_MODULE_CACHE");
	std::string saved = old ? old : "";
	setenv("BPFTIME_CUDA_MODULE_CACHE", "0", 1);
	auto off = module_cache::config_from_env();
	REQUIRE_FALSE(off.enabled);
	REQUIRE_FALSE(module_cache::store(off, KEY, payload()));
	unsetenv("BPFTIME_CUDA_MODULE_CACHE");
	setenv("BPFTIME_CUDA_MODULE_CACHE_DIR", "/nonexistent/x", 1);
	auto on = module_cache::config_from_env();
	REQUIRE(on.enabled);
	REQUIRE(on.dir == "/nonexistent/x");
	REQUIRE(on.max_bytes == 1024ull << 20);
	unsetenv("BPFTIME_CUDA_MODULE_CACHE_DIR");
	if (old)
		setenv("BPFTIME_CUDA_MODULE_CACHE", saved.c_str(), 1);
}

TEST_CASE("Module cache keeps under its size cap", "[module-cache]")
{
	scratch_dir s;
	auto c = cfg_in(s.path, 10000);
	REQUIRE(module_cache::store(c, KEY, payload(4000)));
	const std::string other = module_cache::key("x", "sm_87", {}, 13, 2, "");
	REQUIRE_FALSE(module_cache::store(c, other, payload(8000)));
	REQUIRE_FALSE(module_cache::lookup(c, other).has_value());
	REQUIRE(module_cache::lookup(c, KEY).has_value());
}

TEST_CASE("Module cache key changes with each of its parts", "[module-cache]")
{
	const auto base = module_cache::key("ptx", "sm_87", { "-O3" }, 13, 2, "lib");
	REQUIRE(base.size() == 64);
	REQUIRE(base == module_cache::key("ptx", "sm_87", { "-O3" }, 13, 2, "lib"));
	REQUIRE(base != module_cache::key("ptx2", "sm_87", { "-O3" }, 13, 2, "lib"));
	REQUIRE(base != module_cache::key("ptx", "sm_90", { "-O3" }, 13, 2, "lib"));
	REQUIRE(base != module_cache::key("ptx", "sm_87", { "-O2" }, 13, 2, "lib"));
	REQUIRE(base != module_cache::key("ptx", "sm_87", { "-O3" }, 13, 3, "lib"));
	REQUIRE(base != module_cache::key("ptx", "sm_87", { "-O3" }, 12, 2, "lib"));
	REQUIRE(base != module_cache::key("ptx", "sm_87", { "-O3" }, 13, 2, "lib2"));
}
