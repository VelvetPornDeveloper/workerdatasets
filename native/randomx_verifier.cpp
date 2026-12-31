#include "randomx.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool decode_hex(const std::string& hex, std::vector<uint8_t>& out) {
  if (hex.empty() || (hex.size() & 1u) != 0) return false;
  out.resize(hex.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) {
    int hi = hex_val(hex[i * 2]);
    int lo = hex_val(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return true;
}

void encode_hex(const uint8_t* data, size_t len, char* out) {
  static constexpr char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = kHex[(data[i] >> 4) & 0x0f];
    out[i * 2 + 1] = kHex[data[i] & 0x0f];
  }
  out[len * 2] = '\0';
}

struct VerifierState {
  bool want_fast = true;
  bool using_fast = false;
  bool using_large_pages = false;
  randomx_flags flags = RANDOMX_FLAG_DEFAULT;
  randomx_cache* cache = nullptr;
  randomx_dataset* dataset = nullptr;
  randomx_vm* vm = nullptr;
  std::string seed_hex;

  ~VerifierState() {
    if (vm) randomx_destroy_vm(vm);
    if (dataset) randomx_release_dataset(dataset);
    if (cache) randomx_release_cache(cache);
  }

  bool ensure_cache(const std::string& seed_str, const std::vector<uint8_t>& seed_bytes) {
    if (vm && seed_hex == seed_str) return true;

    if (!cache) {
      randomx_flags base_flags = randomx_get_flags();
      // Try large pages first for lower TLB pressure; fall back cleanly if unavailable.
      auto lp_flags = static_cast<randomx_flags>(base_flags | RANDOMX_FLAG_LARGE_PAGES);
      cache = randomx_alloc_cache(lp_flags);
      if (cache) {
        flags = lp_flags;
        using_large_pages = true;
      } else {
        cache = randomx_alloc_cache(base_flags);
        flags = base_flags;
        using_large_pages = false;
      }
      if (!cache) return false;
    }

    randomx_init_cache(cache, seed_bytes.data(), seed_bytes.size());

    if (want_fast && !dataset) {
      auto fast_flags = static_cast<randomx_flags>(flags | RANDOMX_FLAG_FULL_MEM);
      dataset = randomx_alloc_dataset(fast_flags);
      if (!dataset && using_large_pages) {
        // Retry dataset allocation without large pages (e.g., partial hugepage pool).
        auto fast_no_lp = static_cast<randomx_flags>((flags & ~RANDOMX_FLAG_LARGE_PAGES) | RANDOMX_FLAG_FULL_MEM);
        dataset = randomx_alloc_dataset(fast_no_lp);
      }
      if (dataset) {
        using_fast = true;
      } else {
        std::fprintf(stderr, "randomx-verifier: fast dataset allocation failed, falling back to light mode\n");
        std::fflush(stderr);
        using_fast = false;
      }
    }

    if (using_fast && dataset) {
      const unsigned long item_count = randomx_dataset_item_count();
      const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
      if (threads == 1) {
        randomx_init_dataset(dataset, cache, 0, item_count);
      } else {
        std::vector<std::thread> workers;
        workers.reserve(threads);
        const unsigned long per_thread = item_count / threads;
        for (unsigned i = 0; i < threads; ++i) {
          const unsigned long start = i * per_thread;
          const unsigned long count = (i == threads - 1) ? (item_count - start) : per_thread;
          workers.emplace_back([this, start, count]() {
            randomx_init_dataset(dataset, cache, start, count);
          });
        }
        for (auto& t : workers) t.join();
      }
    }

    if (!vm) {
      auto vm_flags = using_fast ? static_cast<randomx_flags>(flags | RANDOMX_FLAG_FULL_MEM) : flags;
      vm = randomx_create_vm(vm_flags, using_fast ? nullptr : cache, using_fast ? dataset : nullptr);
      if (!vm && using_large_pages) {
        vm_flags = static_cast<randomx_flags>(vm_flags & ~RANDOMX_FLAG_LARGE_PAGES);
        vm = randomx_create_vm(vm_flags, using_fast ? nullptr : cache, using_fast ? dataset : nullptr);
      }
      if (!vm) return false;
      flags = vm_flags;
      std::fprintf(stderr, "randomx-verifier: initialized (mode=%s, large_pages=%d)\n",
                   using_fast ? "fast" : "light",
                   (flags & RANDOMX_FLAG_LARGE_PAGES) != 0);
      std::fflush(stderr);
    } else if (using_fast) {
      randomx_vm_set_dataset(vm, dataset);
    } else {
      randomx_vm_set_cache(vm, cache);
    }

    seed_hex = seed_str;
    return true;
  }
};

// Fast mode için 2 GB'lık RandomX dataset'ini hesaplar ve ham ikili olarak dosyaya yazar.
bool export_dataset(const std::string& seed_hex, const std::string& out_path) {
  std::vector<uint8_t> seed_bytes;
  if (seed_hex.size() != 64 || !decode_hex(seed_hex, seed_bytes)) {
    std::fprintf(stderr, "randomx-verifier: invalid dataset seed\n");
    return false;
  }

  randomx_flags base_flags = randomx_get_flags();
  auto cache_flags = static_cast<randomx_flags>(base_flags | RANDOMX_FLAG_LARGE_PAGES);
  randomx_cache* cache = randomx_alloc_cache(cache_flags);
  if (!cache) {
    cache_flags = base_flags;
    cache = randomx_alloc_cache(cache_flags);
  }
  if (!cache) {
    std::fprintf(stderr, "randomx-verifier: cache allocation failed\n");
    return false;
  }
  randomx_init_cache(cache, seed_bytes.data(), seed_bytes.size());

  auto dataset_flags = static_cast<randomx_flags>(cache_flags | RANDOMX_FLAG_FULL_MEM);
  randomx_dataset* dataset = randomx_alloc_dataset(dataset_flags);
  if (!dataset && (cache_flags & RANDOMX_FLAG_LARGE_PAGES)) {
    dataset_flags = static_cast<randomx_flags>((cache_flags & ~RANDOMX_FLAG_LARGE_PAGES) | RANDOMX_FLAG_FULL_MEM);
    dataset = randomx_alloc_dataset(dataset_flags);
  }
  if (!dataset) {
    randomx_release_cache(cache);
    std::fprintf(stderr, "randomx-verifier: dataset allocation failed\n");
    return false;
  }

  const unsigned long item_count = randomx_dataset_item_count();
  const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
  if (threads == 1) {
    randomx_init_dataset(dataset, cache, 0, item_count);
  } else {
    std::vector<std::thread> workers;
    workers.reserve(threads);
    const unsigned long per_thread = item_count / threads;
    for (unsigned i = 0; i < threads; ++i) {
      const unsigned long start = i * per_thread;
      const unsigned long count = (i == threads - 1) ? (item_count - start) : per_thread;
      workers.emplace_back([dataset, cache, start, count]() {
        randomx_init_dataset(dataset, cache, start, count);
      });
    }
    for (auto& t : workers) t.join();
  }
  randomx_release_cache(cache);

  const size_t bytes = static_cast<size_t>(item_count) * RANDOMX_DATASET_ITEM_SIZE;
  const void* memory = randomx_get_dataset_memory(dataset);
  FILE* file = std::fopen(out_path.c_str(), "wb");
  if (!file) {
    std::fprintf(stderr, "randomx-verifier: cannot open dataset output: %s\n", std::strerror(errno));
    randomx_release_dataset(dataset);
    return false;
  }
  const uint8_t* data = static_cast<const uint8_t*>(memory);
  size_t written = 0;
  bool ok = true;
  while (written < bytes) {
    const size_t chunk = std::min<size_t>(bytes - written, 16u * 1024u * 1024u);
    if (std::fwrite(data + written, 1, chunk, file) != chunk) {
      ok = false;
      break;
    }
    written += chunk;
  }
  if (std::fflush(file) != 0) ok = false;
  if (std::fclose(file) != 0) ok = false;
  randomx_release_dataset(dataset);
  if (!ok) {
    std::fprintf(stderr, "randomx-verifier: dataset write failed\n");
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);

  if (argc == 4 && std::strcmp(argv[1], "--export-dataset") == 0) {
    return export_dataset(argv[2], argv[3]) ? 0 : 1;
  }

  VerifierState state;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--fast") == 0) {
      state.want_fast = true;
    } else if (std::strcmp(argv[i], "--light") == 0) {
      state.want_fast = false;
    }
  }

  std::fprintf(stderr, "randomx-verifier: started (mode=%s, jit=%d, hard_aes=%d, argon2_avx2=%d)\n",
               state.want_fast ? "fast" : "light",
               (randomx_get_flags() & RANDOMX_FLAG_JIT) != 0,
               (randomx_get_flags() & RANDOMX_FLAG_HARD_AES) != 0,
               (randomx_get_flags() & RANDOMX_FLAG_ARGON2_AVX2) != 0);
  std::fflush(stderr);

  std::string line;
  std::vector<uint8_t> seed_bytes;
  std::vector<uint8_t> blob_bytes;
  std::array<uint8_t, RANDOMX_HASH_SIZE> hash{};
  std::array<char, RANDOMX_HASH_SIZE * 2 + 1> hash_hex{};

  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    std::istringstream iss(line);
    std::string id, seed_str, blob_str;
    if (!(iss >> id >> seed_str >> blob_str)) {
      std::fprintf(stdout, "%s ERR invalid_request\n", id.empty() ? "0" : id.c_str());
      std::fflush(stdout);
      continue;
    }
    if (seed_str.size() != 64 || !decode_hex(seed_str, seed_bytes) || !decode_hex(blob_str, blob_bytes)) {
      std::fprintf(stdout, "%s ERR invalid_hex\n", id.c_str());
      std::fflush(stdout);
      continue;
    }
    if (!state.ensure_cache(seed_str, seed_bytes)) {
      std::fprintf(stdout, "%s ERR init_failed\n", id.c_str());
      std::fflush(stdout);
      continue;
    }
    randomx_calculate_hash(state.vm, blob_bytes.data(), blob_bytes.size(), hash.data());
    encode_hex(hash.data(), hash.size(), hash_hex.data());
    std::fprintf(stdout, "%s %s\n", id.c_str(), hash_hex.data());
    std::fflush(stdout);
  }

  return 0;
}
