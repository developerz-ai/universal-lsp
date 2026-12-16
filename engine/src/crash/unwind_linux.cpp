// Linux: the C++ runtime's own unwinder, over the .eh_frame every binary here
// carries for exceptions — stripped or not, no frame pointers needed. It walks
// out of the signal handler through the kernel's signal frame into the code that
// faulted, and reads without a lock (musl; glibc from 2.35).
//
// What it cannot do is start in code without unwind tables: musl's, which the
// published binary links statically (a memcpy of a bad pointer, abort()), or no
// code at all (a call through null). `step_out` then moves the interrupted context
// to the first caller that has tables, and the walk goes on from there.
#include "crash/unwind.hpp"

#include <elf.h>
#include <link.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>

#include <bit>
#include <cstring>

namespace ulsp::crash::detail {
namespace {

#if defined(__x86_64__)
std::uintptr_t pc_of(const ucontext_t& c) noexcept {
    return static_cast<std::uintptr_t>(c.uc_mcontext.gregs[REG_RIP]);
}

std::uintptr_t sp_of(const ucontext_t& c) noexcept {
    return static_cast<std::uintptr_t>(c.uc_mcontext.gregs[REG_RSP]);
}

/// As if the callee had returned to `address`, popped from `slot`.
void return_to(ucontext_t& c, std::uintptr_t address, std::uintptr_t slot) noexcept {
    c.uc_mcontext.gregs[REG_RIP] = static_cast<greg_t>(address);
    c.uc_mcontext.gregs[REG_RSP] = std::bit_cast<greg_t>(slot + sizeof(address));
}

/// The instruction before `address` is a call: `address` was pushed by one.
bool follows_call(std::uintptr_t address) noexcept {
    const auto* p = std::bit_cast<const unsigned char*>(address);
    const auto indirect = [p](int at, unsigned reg_bits, unsigned modrm) {
        return p[at] == 0xFF && (p[at + 1] & reg_bits) == modrm;
    };
    return p[-5] == 0xE8 ||            // call rel32
           indirect(-2, 0xF8, 0xD0) || // call reg
           indirect(-3, 0xF8, 0x50) || // call [reg + disp8]
           indirect(-4, 0xFF, 0x54) || // call [sib + disp8]
           indirect(-6, 0xF8, 0x90) || // call [reg + disp32]
           indirect(-6, 0xFF, 0x15) || // call [rip + disp32]
           indirect(-7, 0xFF, 0x94);   // call [sib + disp32]
}
#elif defined(__aarch64__)
std::uintptr_t pc_of(const ucontext_t& c) noexcept {
    return c.uc_mcontext.pc;
}

std::uintptr_t sp_of(const ucontext_t& c) noexcept {
    return c.uc_mcontext.sp;
}

void return_to(ucontext_t& c, std::uintptr_t address, std::uintptr_t slot) noexcept {
    c.uc_mcontext.pc = address;
    c.uc_mcontext.sp = slot + sizeof(address);
}

bool follows_call(std::uintptr_t address) noexcept {
    std::uint32_t instruction = 0;
    std::memcpy(&instruction, std::bit_cast<const void*>(address - 4), sizeof(instruction));
    return (instruction & 0xFC000000U) == 0x94000000U || // bl
           (instruction & 0xFFFFFC1FU) == 0xD63F0000U;   // blr
}
#endif

bool has_unwind_entry(std::uintptr_t address) noexcept {
    // It looks up the byte before: right for a return address, hence the + 1.
    return _Unwind_FindEnclosingFunction(std::bit_cast<void*>(address + 1)) != nullptr;
}

/// The longest instruction `follows_call` looks back over.
constexpr std::uintptr_t longest_call = 7;

bool is_return_address(const Module& module, std::uintptr_t word) noexcept {
    return module.has_code(word) && module.has_code(word - longest_call) && follows_call(word) &&
           has_unwind_entry(word - 1);
}

/// When the interrupted code has no unwind entry, makes `context` the caller's:
/// the first return address up the stack, read through the kernel so an address
/// that is not mapped ends the search instead of the process.
void step_out(ucontext_t& context, const Module& module) noexcept {
    if (has_unwind_entry(pc_of(context))) {
        return;
    }
#if defined(__aarch64__)
    // A leaf (memcpy) keeps its return address in the link register.
    if (is_return_address(module, context.uc_mcontext.regs[30])) {
        context.uc_mcontext.pc = context.uc_mcontext.regs[30];
        return;
    }
#endif
    // Room for the deepest frames of musl that call nothing of ours (printf's buffers).
    constexpr std::size_t search_bytes = std::size_t{16} << 10;
    static std::array<std::uintptr_t, 64> chunk;
    std::uintptr_t slot = sp_of(context) & ~(sizeof(std::uintptr_t) - 1);
    for (std::size_t seen = 0; seen < search_bytes; seen += sizeof(chunk)) {
        const iovec local{chunk.data(), sizeof(chunk)};
        const iovec remote{std::bit_cast<void*>(slot), sizeof(chunk)};
        const ssize_t got = ::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0);
        if (got <= 0) {
            return;
        }
        for (std::size_t i = 0; i < static_cast<std::size_t>(got) / sizeof(chunk[0]); ++i) {
            if (is_return_address(module, chunk[i])) {
                return_to(context, chunk[i], slot + (i * sizeof(chunk[0])));
                return;
            }
        }
        slot += sizeof(chunk);
    }
}

struct Walk {
    Frames* out;
    /// Skip frames until this address: the handler's own come first.
    std::uintptr_t from = 0;
    bool started = false;
};

_Unwind_Reason_Code on_frame(_Unwind_Context* context, void* argument) {
    auto& walk = *static_cast<Walk*>(argument);
    int exact = 0; // set where the address is an interrupted instruction, not a return address
    const std::uintptr_t ip = _Unwind_GetIPInfo(context, &exact);
    walk.started = walk.started || ip == walk.from;
    if (walk.started && ip != 0) {
        // `from` is where step_out left it: a return address too, unless it did nothing.
        walk.out->add(exact != 0 ? ip : ip - 1);
    }
    return walk.out->count < max_frames ? _URC_NO_REASON : _URC_END_OF_STACK;
}

std::string_view gnu_build_id(const dl_phdr_info& info, const ElfW(Phdr) & note) noexcept {
    static FixedText<64> id;
    const auto* at = std::bit_cast<const char*>(info.dlpi_addr + note.p_vaddr);
    const char* const end = at + note.p_memsz;
    while (at + sizeof(ElfW(Nhdr)) <= end) {
        ElfW(Nhdr) header;
        std::memcpy(&header, at, sizeof(header));
        const char* const name = at + sizeof(header);
        const char* const bytes = name + ((header.n_namesz + 3U) & ~3U);
        if (header.n_type == NT_GNU_BUILD_ID && header.n_namesz == 4 &&
            std::memcmp(name, "GNU", 4) == 0) {
            id.clear();
            for (std::size_t i = 0; i < header.n_descsz; ++i) {
                const auto byte = static_cast<unsigned char>(bytes[i]);
                id << std::string_view(&"0123456789abcdef"[byte >> 4U], 1)
                   << std::string_view(&"0123456789abcdef"[byte & 0xFU], 1);
            }
            return id.view();
        }
        at = bytes + ((header.n_descsz + 3U) & ~3U);
    }
    return {};
}

struct Found {
    Module module;
    std::string_view build_id;
};

int on_module(dl_phdr_info* info, std::size_t /*size*/, void* argument) {
    auto& found = *static_cast<Found*>(argument);
    found.module.base = info->dlpi_addr;
    for (std::size_t i = 0; i < info->dlpi_phnum; ++i) {
        const auto& header = info->dlpi_phdr[i];
        if (header.p_type == PT_LOAD && (header.p_flags & PF_X) != 0) {
            found.module.text_begin = info->dlpi_addr + header.p_vaddr;
            found.module.text_end = found.module.text_begin + header.p_memsz;
        } else if (header.p_type == PT_NOTE && found.build_id.empty()) {
            found.build_id = gnu_build_id(*info, header);
        }
    }
    return 1; // the first one is the executable
}

Found find() noexcept {
    Found found;
    ::dl_iterate_phdr(on_module, &found);
    return found;
}

} // namespace

Module find_module() noexcept {
    return find().module;
}

std::string_view find_build_id() noexcept {
    return find().build_id;
}

void unwind(void* context, const Module& module, Frames& out) noexcept {
    auto& interrupted = *static_cast<ucontext_t*>(context);
    const std::uintptr_t pc = pc_of(interrupted);
    const std::uintptr_t sp = sp_of(interrupted);
    step_out(interrupted, module);
    const std::uintptr_t from = pc_of(interrupted);
    if (from != pc) {
        out.add(pc); // the faulting instruction itself, which the walk no longer visits
    }
    const std::size_t before = out.count;
    Walk walk{&out, from};
    _Unwind_Backtrace(on_frame, &walk);
    if (out.count == before) {
        out.add(from);
    } else if (from != pc) {
        --out.address[before]; // the signal frame calls it exact; it is a return address
    }
#if defined(__x86_64__)
    interrupted.uc_mcontext.gregs[REG_RIP] = static_cast<greg_t>(pc);
    interrupted.uc_mcontext.gregs[REG_RSP] = static_cast<greg_t>(sp);
#elif defined(__aarch64__)
    interrupted.uc_mcontext.pc = pc;
    interrupted.uc_mcontext.sp = sp;
#endif
}

void capture_here(Frames& out) noexcept {
    Walk walk{&out, 0, true};
    _Unwind_Backtrace(on_frame, &walk);
}

} // namespace ulsp::crash::detail
