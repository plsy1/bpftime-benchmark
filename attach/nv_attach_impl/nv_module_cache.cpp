#include "nv_module_cache.hpp"

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <random>
#include <spdlog/spdlog.h>
#include <sys/stat.h>
#include <unistd.h>

namespace bpftime
{
namespace attach
{
namespace module_cache
{
namespace
{
// Entry: magic, payload size (u64, little endian on our targets), the
// payload's sha256, the payload.
constexpr char MAGIC[8] = { 'B', 'P', 'F', 'T', 'M', 'C', '0', '1' };
constexpr size_t HEADER = sizeof(MAGIC) + sizeof(uint64_t) + SHA256_DIGEST_LENGTH;

std::atomic<bool> warned_dir{ false };
std::atomic<bool> warned_cap{ false };

// A directory the cache may use: a directory (not a link) owned by the
// effective user and not group- or other-writable.
bool dir_is_ours(const std::string &dir, bool warn)
{
	struct stat st;
	if (lstat(dir.c_str(), &st) != 0)
		return false;
	bool ours = S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
		    (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
	if (!ours && warn && !warned_dir.exchange(true))
		SPDLOG_WARN(
			"CUDA module cache: {} is not a directory of this user closed to others; the cache is not used",
			dir);
	return ours;
}

bool write_all(int fd, const void *data, size_t size)
{
	const auto *p = static_cast<const uint8_t *>(data);
	while (size > 0) {
		ssize_t n = write(fd, p, size);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return false;
		}
		p += n;
		size -= (size_t)n;
	}
	return true;
}

bool read_all(int fd, void *data, size_t size)
{
	auto *p = static_cast<uint8_t *>(data);
	while (size > 0) {
		ssize_t n = read(fd, p, size);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return false;
		}
		if (n == 0)
			return false;
		p += n;
		size -= (size_t)n;
	}
	return true;
}

std::string hex(const unsigned char *d, size_t n)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	out.reserve(n * 2);
	for (size_t i = 0; i < n; i++) {
		out.push_back(digits[d[i] >> 4]);
		out.push_back(digits[d[i] & 15]);
	}
	return out;
}

std::string entry_path(const config &cfg, const std::string &key)
{
	return cfg.dir + "/" + key + ".cubin";
}
} // namespace

config config_from_env()
{
	config c;
	if (const char *on = getenv("BPFTIME_CUDA_MODULE_CACHE");
	    on && strcmp(on, "0") == 0)
		return c;
	if (const char *d = getenv("BPFTIME_CUDA_MODULE_CACHE_DIR"); d && *d)
		c.dir = d;
	else if (const char *x = getenv("XDG_CACHE_HOME"); x && x[0] == '/')
		c.dir = std::string(x) + "/bpftime/cuda-modules";
	else if (const char *h = getenv("HOME"); h && h[0] == '/')
		c.dir = std::string(h) + "/.cache/bpftime/cuda-modules";
	else
		return c;
	uint64_t mb = 1024;
	if (const char *m = getenv("BPFTIME_CUDA_MODULE_CACHE_MAX_MB"); m && *m) {
		char *end = nullptr;
		unsigned long long v = strtoull(m, &end, 10);
		if (end != m && *end == '\0')
			mb = v;
	}
	c.max_bytes = mb * 1024ull * 1024ull;
	c.enabled = true;
	return c;
}

std::string key(const std::string &ptx, const std::string &sm_arch,
		const std::vector<std::string> &options, unsigned major,
		unsigned minor, const std::string &compiler_identity)
{
	std::string head = "bpftime-cuda-module-cache 1\nsm " + sm_arch +
			   "\ncompiler " + std::to_string(major) + "." +
			   std::to_string(minor) + "\nlibrary " +
			   compiler_identity + "\n";
	for (const auto &o : options)
		head += "option " + o + "\n";
	head += "ptx " + std::to_string(ptx.size()) + "\n";
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int len = 0;
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	bool ok = ctx != nullptr &&
		  EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) == 1 &&
		  EVP_DigestUpdate(ctx, head.data(), head.size()) == 1 &&
		  EVP_DigestUpdate(ctx, ptx.data(), ptx.size()) == 1 &&
		  EVP_DigestFinal_ex(ctx, digest, &len) == 1;
	EVP_MD_CTX_free(ctx);
	if (!ok)
		return std::string();
	return hex(digest, len);
}

std::string file_identity(const std::string &path)
{
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
		return path;
	return path + " " + std::to_string((long long)st.st_size) + " " +
	       std::to_string((long long)st.st_mtim.tv_sec * 1000000000ll +
			      st.st_mtim.tv_nsec);
}

std::optional<std::vector<uint8_t>> lookup(const config &cfg,
					   const std::string &key)
{
	if (!cfg.enabled)
		return std::nullopt;
	try {
		struct stat dst;
		if (lstat(cfg.dir.c_str(), &dst) != 0)
			return std::nullopt; // no cache yet
		if (!dir_is_ours(cfg.dir, true))
			return std::nullopt;
		const std::string path = entry_path(cfg, key);
		int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0) {
			if (errno != ENOENT)
				SPDLOG_DEBUG("CUDA module cache: {} not used ({})",
					     path, strerror(errno));
			return std::nullopt;
		}
		std::optional<std::vector<uint8_t>> result;
		struct stat st;
		if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
		    st.st_uid == geteuid() &&
		    (st.st_mode & (S_IWGRP | S_IWOTH)) == 0 &&
		    (uint64_t)st.st_size > HEADER &&
		    (uint64_t)st.st_size - HEADER <= cfg.max_bytes) {
			std::vector<uint8_t> all((size_t)st.st_size);
			if (read_all(fd, all.data(), all.size())) {
				uint64_t payload_size;
				memcpy(&payload_size, all.data() + sizeof(MAGIC),
				       sizeof(payload_size));
				unsigned char digest[SHA256_DIGEST_LENGTH];
				const uint8_t *payload = all.data() + HEADER;
				if (memcmp(all.data(), MAGIC, sizeof(MAGIC)) == 0 &&
				    payload_size == all.size() - HEADER) {
					SHA256(payload, payload_size, digest);
					if (memcmp(digest,
						   all.data() + sizeof(MAGIC) +
							   sizeof(uint64_t),
						   sizeof(digest)) == 0)
						result.emplace(payload,
							       payload + payload_size);
				}
			}
		}
		close(fd);
		if (!result)
			SPDLOG_WARN(
				"CUDA module cache: {} is not a valid entry of this user; compiling instead",
				path);
		return result;
	} catch (...) {
		return std::nullopt;
	}
}

bool store(const config &cfg, const std::string &key,
	   const std::vector<uint8_t> &cubin)
{
	if (!cfg.enabled || cubin.empty())
		return false;
	std::string tmp;
	try {
		struct stat dst;
		if (lstat(cfg.dir.c_str(), &dst) != 0) {
			if (errno != ENOENT)
				return false;
			std::error_code ec;
			std::filesystem::create_directories(cfg.dir, ec);
			if (ec)
				return false;
			chmod(cfg.dir.c_str(), 0700);
		}
		if (!dir_is_ours(cfg.dir, true))
			return false;
		uint64_t total = 0;
		if (DIR *d = opendir(cfg.dir.c_str()); d != nullptr) {
			while (auto *e = readdir(d)) {
				std::string n = e->d_name;
				if (n.size() < 7 ||
				    n.compare(n.size() - 6, 6, ".cubin") != 0)
					continue;
				struct stat st;
				if (fstatat(dirfd(d), e->d_name, &st,
					    AT_SYMLINK_NOFOLLOW) == 0 &&
				    S_ISREG(st.st_mode))
					total += (uint64_t)st.st_size;
			}
			closedir(d);
		}
		if (total + HEADER + cubin.size() > cfg.max_bytes) {
			if (!warned_cap.exchange(true))
				SPDLOG_INFO(
					"CUDA module cache: {} holds {} bytes, the cap is {}; new entries are not stored",
					cfg.dir, total, cfg.max_bytes);
			return false;
		}
		std::random_device rd;
		tmp = cfg.dir + "/." + key + "." + std::to_string(getpid()) +
		      "." + std::to_string(rd()) + ".tmp";
		int fd = open(tmp.c_str(),
			      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
			      0600);
		if (fd < 0)
			return false;
		unsigned char digest[SHA256_DIGEST_LENGTH];
		SHA256(cubin.data(), cubin.size(), digest);
		const uint64_t payload_size = cubin.size();
		bool ok = write_all(fd, MAGIC, sizeof(MAGIC)) &&
			  write_all(fd, &payload_size, sizeof(payload_size)) &&
			  write_all(fd, digest, sizeof(digest)) &&
			  write_all(fd, cubin.data(), cubin.size());
		ok = (close(fd) == 0) && ok;
		if (!ok || rename(tmp.c_str(), entry_path(cfg, key).c_str()) != 0) {
			unlink(tmp.c_str());
			return false;
		}
		return true;
	} catch (...) {
		if (!tmp.empty())
			unlink(tmp.c_str());
		return false;
	}
}

} // namespace module_cache
} // namespace attach
} // namespace bpftime
