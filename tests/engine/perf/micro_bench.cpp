// One micro kernel per process, for the instruction-count gate
// (scripts/perf/micro.ts, docs/engine/performance.md §Gates):
//
//   engine_micro_bench --list
//   valgrind --tool=callgrind --toggle-collect='*micro_kernel_measured*'
//            engine_micro_bench <kernel>
//
// Prints one `json {...}` line: the kernel, its checksum, the heap
// allocations of the measured part, and the toolchain the counts belong to
// (instruction counts are a property of the compiler as much as the code).
#include "counted_alloc.hpp"
#include "micro_kernels.hpp"

#include <cstdio>
#include <exception>
#include <span>
#include <string>

namespace {

/// The one frame callgrind counts. Not inlined, so --toggle-collect finds it.
[[gnu::noinline]] std::uint64_t micro_kernel_measured(ulsp::perf::Kernel& kernel) {
    return kernel.run();
}

#if defined(__clang__)
constexpr const char* kToolchain = "clang " __clang_version__;
#elif defined(__GNUC__)
constexpr const char* kToolchain = "gcc " __VERSION__;
#else
constexpr const char* kToolchain = "unknown";
#endif

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() != 2) {
        std::fprintf(stderr, "usage: engine_micro_bench --list | <kernel>\n");
        return 2;
    }
    const std::string name = args[1];
    try {
        if (name == "--list") {
            for (const auto& k : ulsp::perf::kernels()) {
                std::printf("%.*s\t%.*s\n", static_cast<int>(k.name.size()), k.name.data(),
                            static_cast<int>(k.what.size()), k.what.data());
            }
            return 0;
        }
        const auto& spec = ulsp::perf::kernel(name);
        const auto kernel = spec.prepare(1);
        std::uint64_t checksum = 0;
        const auto allocs =
            ulsp::perf::count_allocations([&] { checksum = micro_kernel_measured(*kernel); });
        std::printf("json {\"kernel\":\"%s\",\"checksum\":%llu,\"allocs\":%llu,"
                    "\"alloc_bytes\":%llu,\"toolchain\":\"%s\"}\n",
                    name.c_str(), static_cast<unsigned long long>(checksum),
                    static_cast<unsigned long long>(allocs.calls),
                    static_cast<unsigned long long>(allocs.bytes), kToolchain);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "engine_micro_bench: %s\n", e.what());
        return 2;
    }
}
