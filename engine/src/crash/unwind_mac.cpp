// macOS: the frame-pointer chain. Apple's ABI keeps one in every function (arm64
// mandates it, clang keeps it on x86-64), the system libraries included.
// backtrace() is not used in the handler: it refuses a walk that starts on the
// alternate signal stack.
// Compiled only on __APPLE__ (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(__APPLE__)
#include "crash/unwind.hpp"

#include <execinfo.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <sys/ucontext.h>

#include <cstring>

namespace ulsp::crash::detail {
namespace {

struct Registers {
    std::uintptr_t pc = 0;
    std::uintptr_t lr = 0; // 0 where the architecture has none
    std::uintptr_t fp = 0;
    std::uintptr_t sp = 0;
};

Registers registers_of(const ucontext_t& context) noexcept {
    const auto& s = context.uc_mcontext->__ss;
#if defined(__aarch64__)
    return {static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_pc(s)),
            static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_lr(s)),
            static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_fp(s)),
            static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_sp(s))};
#else
    return {static_cast<std::uintptr_t>(s.__rip), 0, static_cast<std::uintptr_t>(s.__rbp),
            static_cast<std::uintptr_t>(s.__rsp)};
#endif
}

/// Through the kernel: an address that is not mapped is a false, not a fault.
bool read_memory(std::uintptr_t from, void* to, std::size_t bytes) noexcept {
    vm_size_t got = 0;
    return ::vm_read_overwrite(::mach_task_self(), from, bytes, reinterpret_cast<vm_address_t>(to),
                               &got) == KERN_SUCCESS &&
           got == bytes;
}

/// Calls `visit` with each load command of the executable.
template <class Visit>
void for_each_command(Visit&& visit) noexcept {
    const auto* header = reinterpret_cast<const mach_header_64*>(::_dyld_get_image_header(0));
    const auto* at = reinterpret_cast<const char*>(header + 1);
    for (std::uint32_t i = 0; i < header->ncmds; ++i) {
        const auto* command = reinterpret_cast<const load_command*>(at);
        visit(*command);
        at += command->cmdsize;
    }
}

} // namespace

Module find_module() noexcept {
    Module module;
    module.base = static_cast<std::uintptr_t>(::_dyld_get_image_vmaddr_slide(0));
    for_each_command([&](const load_command& command) {
        const auto& segment = reinterpret_cast<const segment_command_64&>(command);
        if (command.cmd == LC_SEGMENT_64 && std::strcmp(segment.segname, SEG_TEXT) == 0) {
            module.text_begin = module.base + segment.vmaddr;
            module.text_end = module.text_begin + segment.vmsize;
        }
    });
    return module;
}

std::string_view find_build_id() noexcept {
    static FixedText<32> id;
    id.clear();
    for_each_command([](const load_command& command) {
        if (command.cmd == LC_UUID) {
            for (const unsigned char byte : reinterpret_cast<const uuid_command&>(command).uuid) {
                id << std::string_view(&"0123456789abcdef"[byte >> 4U], 1)
                   << std::string_view(&"0123456789abcdef"[byte & 0xFU], 1);
            }
        }
    });
    return id.view();
}

void unwind(void* context, const Module& module, Frames& out) noexcept {
    const Registers start = registers_of(*static_cast<ucontext_t*>(context));
    out.add(start.pc);
    std::uintptr_t fp = start.fp;
    if (!module.has_code(start.pc) && module.has_code(start.lr)) {
        out.add(start.lr - 1); // a leaf of the system's, or a call through null
    }
    // x86-64 has no link register: a call through null pushed its return address,
    // and the callee never ran to push a frame, so the caller is at the stack's top
    // and the frame pointer is still the caller's.
    std::uintptr_t returned = 0;
    if (start.pc == 0 && start.lr == 0 && read_memory(start.sp, &returned, sizeof(returned)) &&
        module.has_code(returned)) {
        out.add(returned - 1);
    }
    while (fp != 0 && fp % sizeof(void*) == 0 && out.count < max_frames) {
        std::array<std::uintptr_t, 2> record{}; // the caller's frame pointer, the return address
        if (!read_memory(fp, record.data(), sizeof(record)) || record[1] == 0) {
            return;
        }
        out.add(record[1] - 1);
        if (record[0] <= fp) {
            return; // the chain only goes up the stack
        }
        fp = record[0];
    }
}

void capture_here(Frames& out) noexcept {
    std::array<void*, max_frames> addresses{};
    const int count = ::backtrace(addresses.data(), static_cast<int>(addresses.size()));
    for (int i = 0; i < count; ++i) {
        out.add(reinterpret_cast<std::uintptr_t>(addresses[static_cast<std::size_t>(i)]) - 1);
    }
}

} // namespace ulsp::crash::detail

#endif // defined(__APPLE__)
