// Crashes on request, in a function handler_test.cpp can find in the crash file:
//   crash_probe <crash dir> <how>
// Prints where that function is, as the crash file counts addresses.
#include "crash/record.hpp"
#include "engine/core/error.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/crash/crash.hpp"

#include <fcntl.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#include <unistd.h>
#if defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace ulsp::test {

std::atomic<bool> first_describing{false};

/// Described by the first terminate: what() holds the first thread inside its
/// terminate handler until the second has reached its own and is waiting there.
/// A second that does not wait aborts instead, and its record wins every time.
struct SlowToDescribe : std::exception {
    const char* what() const noexcept override {
        first_describing.store(true);
        while (ulsp::crash::detail::state().parked.load() == 0) {
        }
        return "first";
    }
};

} // namespace ulsp::test

namespace {

/// Values the compiler cannot see through, so every crash below is a real one.
volatile std::uintptr_t bad_address = 0x18;
volatile std::size_t length = 4096;
volatile int deepest = -1; // never reached: a recursion the compiler cannot call infinite
using Function = void (*)();
Function volatile nothing = nullptr;

[[gnu::noinline]] int overflow_the_stack(int depth) {
    if (depth == deepest) {
        return 0;
    }
    volatile char frame[512];
    frame[static_cast<std::size_t>(depth) % sizeof(frame)] = 1;
    const int deeper = overflow_the_stack(depth + 1);
    return deeper + frame[7];
}

[[gnu::noinline]] void crash_here(std::string_view how) {
    if (how == "null") {
        *std::bit_cast<volatile int*>(std::uintptr_t{bad_address}) = 1;
    } else if (how == "memcpy") {
        std::array<char, 8192> to{};
        std::memcpy(to.data(), std::bit_cast<const void*>(std::uintptr_t{bad_address}), length);
        std::printf("%d", to[0]);
    } else if (how == "call-null") {
        nothing();
    } else if (how == "abort") {
        std::abort();
    } else if (how == "engine-error") {
        // Made in the engine, as a real one is: its place is on the build's list.
        const ulsp::core::NewFile file("/zq-canary/zq-canary.ts");
    } else if (how == "filesystem-error") {
        (void)std::filesystem::file_size("/zq-canary/zq-canary.ts");
    } else if (how == "two-terminates") {
        // A second thread terminates while this one's terminate is recording: it
        // must wait, or its abort ends the process first, recorded without ours.
        std::thread([] {
            const ulsp::crash::ThreadScope thread("worker");
            while (!ulsp::test::first_describing.load()) {
            }
            throw std::length_error("second");
        }).detach();
        throw ulsp::test::SlowToDescribe();
    } else if (how == "std-error") {
        throw std::out_of_range("map::at");
    } else if (how == "smashed-stack") {
        // Every frame above this one becomes addresses that are not mapped.
        volatile std::uintptr_t here = 0;
        for (volatile std::uintptr_t* slot = &here; slot < &here + 256; ++slot) {
            *slot = 0x4141414141414141;
        }
        *std::bit_cast<volatile int*>(std::uintptr_t{bad_address}) = 1;
    } else if (how == "overflow") {
        overflow_the_stack(0);
    } else if (how == "no-descriptors") {
        const rlimit limit{16, 16};
        ::setrlimit(RLIMIT_NOFILE, &limit);
        while (::open("/dev/null", O_RDONLY) >= 0) {
        }
        *std::bit_cast<volatile int*>(std::uintptr_t{bad_address}) = 1;
    }
    asm volatile(""); // not a tail call: this frame stays on the stack
}

#if defined(__APPLE__)
/// Lets everyone read what is created in `dir` from now on: an inheritable grant
/// the owner adds after the handler checked the directory.
void grant_everyone_read(const char* dir) {
    acl_t acl = ::acl_init(1);
    acl_entry_t entry = nullptr;
    acl_permset_t perms = nullptr;
    acl_flagset_t flags = nullptr;
    uuid_t everyone{};
    const bool built =
        ::mbr_gid_to_uuid(12, everyone) == 0 && ::acl_create_entry(&acl, &entry) == 0 &&
        ::acl_set_tag_type(entry, ACL_EXTENDED_ALLOW) == 0 &&
        ::acl_set_qualifier(entry, everyone) == 0 && ::acl_get_permset(entry, &perms) == 0 &&
        ::acl_add_perm(perms, ACL_READ_DATA) == 0 && ::acl_set_permset(entry, perms) == 0 &&
        ::acl_get_flagset_np(entry, &flags) == 0 &&
        ::acl_add_flag_np(flags, ACL_ENTRY_FILE_INHERIT) == 0 &&
        ::acl_add_flag_np(flags, ACL_ENTRY_ONLY_INHERIT) == 0 &&
        ::acl_set_flagset_np(entry, flags) == 0 && ::acl_set_file(dir, ACL_TYPE_EXTENDED, acl) == 0;
    ::acl_free(acl);
    if (!built) {
        std::_Exit(125); // the test sees no crash, and says so
    }
}
#endif

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        return 2;
    }
#if defined(__linux__)
    ::prctl(PR_SET_DUMPABLE, 0); // a desktop's core dump handler takes a second per crash
#endif
    ulsp::crash::install(argv[1]);
    ulsp::crash::set_process("cli", "probe");
    std::string how = argv[2];
#if defined(__APPLE__)
    if (how == "grant-then-null") {
        grant_everyone_read(argv[1]);
        how = "null";
    }
#endif
    const auto base = ulsp::crash::detail::find_module().base;
    const bool deep = how == "overflow";
    std::printf("%jx\n",
                static_cast<std::uintmax_t>(reinterpret_cast<std::uintptr_t>(
                                                deep ? reinterpret_cast<void*>(overflow_the_stack)
                                                     : reinterpret_cast<void*>(crash_here)) -
                                            base));
    std::fflush(stdout);
    std::thread([&] {
        const ulsp::crash::ThreadScope thread("probe thread");
        const ulsp::crash::Doing request(&ulsp::crash::Activity::request, "tools/call");
        const ulsp::crash::Doing language(&ulsp::crash::Activity::language, "typescript");
        crash_here(how);
    }).join();
    return 0;
}
