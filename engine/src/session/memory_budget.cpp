#include "engine/session/memory_budget.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <limits>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ulsp::session {
namespace {

// Per-item weights of `estimate_bytes`: container overhead plus typical payload.
constexpr std::uint64_t per_file = 512;
constexpr std::uint64_t per_def = 160;
constexpr std::uint64_t per_ref = 48;
constexpr std::uint64_t per_import = 64;
constexpr std::uint64_t per_symbol = 128;
constexpr std::uint64_t per_node = 96;

core::ConfigError bad_budget(std::string_view text, const std::string& why) {
    return core::ConfigError("session::memory_budget",
                             "ULSP_MEMORY_BUDGET='" + std::string(text) + "' " + why,
                             "set it to a positive size such as 512M or 2G, or unset it");
}

} // namespace

std::uint64_t default_memory_budget(std::uint64_t total_ram) noexcept {
    return std::min(total_ram / 4, max_default_budget);
}

std::uint64_t parse_memory_budget(std::string_view text) {
    std::size_t i = 0;
    std::uint64_t value = 0;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])) != 0) {
        const auto digit = static_cast<std::uint64_t>(text[i] - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) {
            throw bad_budget(text, "overflows 64 bits");
        }
        value = value * 10 + digit;
        ++i;
    }
    if (i == 0) {
        throw bad_budget(text, "does not start with a number");
    }
    std::string unit(text.substr(i));
    std::ranges::transform(unit, unit.begin(),
                           [](char c) { return static_cast<char>(std::toupper(c)); });
    unsigned shift = 0;
    if (!unit.empty() && (unit[0] == 'K' || unit[0] == 'M' || unit[0] == 'G')) {
        shift = unit[0] == 'K' ? 10U : unit[0] == 'M' ? 20U : 30U;
        unit.erase(0, 1);
    }
    if (!unit.empty() && unit != "B" && unit != "IB") {
        throw bad_budget(text, "has an unknown unit");
    }
    if (value == 0) {
        throw bad_budget(text, "is zero");
    }
    if (value > (std::numeric_limits<std::uint64_t>::max() >> shift)) {
        throw bad_budget(text, "overflows 64 bits");
    }
    return value << shift;
}

std::uint64_t total_ram() {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (::GlobalMemoryStatusEx(&status) == 0) {
        throw core::IoError("session::total_ram", "GlobalMemoryStatusEx failed",
                            "set ULSP_MEMORY_BUDGET explicitly");
    }
    return status.ullTotalPhys;
#else
    const long pages = ::sysconf(_SC_PHYS_PAGES);
    const long page = ::sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page <= 0) {
        throw core::IoError("session::total_ram", "sysconf cannot tell the physical memory",
                            "set ULSP_MEMORY_BUDGET explicitly");
    }
    return static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page);
#endif
}

std::uint64_t memory_budget(const char* env_value) {
    if (env_value != nullptr) {
        return parse_memory_budget(env_value);
    }
    return default_memory_budget(total_ram());
}

std::vector<std::size_t> choose_evictions(std::vector<EvictionCandidate> loaded,
                                          std::uint64_t budget) {
    std::uint64_t total = 0;
    for (const auto& c : loaded) {
        total += c.bytes;
    }
    std::ranges::sort(loaded, [](const EvictionCandidate& a, const EvictionCandidate& b) {
        const bool a_idle = a.sessions == 0;
        const bool b_idle = b.sessions == 0;
        return a_idle != b_idle ? a_idle : a.last_used < b.last_used;
    });
    std::vector<std::size_t> out;
    for (const auto& c : loaded) {
        if (total <= budget) {
            break;
        }
        out.push_back(c.id);
        total -= c.bytes;
    }
    return out;
}

std::uint64_t estimate_bytes(const indexer::IndexSnapshot& snap) {
    std::uint64_t bytes = 0;
    for (const auto& record : snap.files()) {
        bytes += per_file + record->path.size() + record->config.size();
        if (record->is_config()) {
            continue;
        }
        const auto& ex = *record->extracted;
        if (!ex.decoded()) {
            // Still encoded in the mapped segment: clean pages, no heap.
            bytes += per_def * ex.summary().defs;
            continue;
        }
        const auto& facts = ex.facts();
        bytes += facts.strings.size() + per_def * facts.defs.size() + per_ref * facts.refs.size() +
                 per_import * facts.imports.size();
    }
    return bytes + per_symbol * snap.symbol_count() + per_node * snap.graph().size();
}

std::optional<ProcessMemory> process_memory() {
#if defined(__linux__)
    // statm: size resident shared text lib data dt, in pages. `shared` is the
    // file-backed part of resident: mapped cache pages, binaries.
    std::ifstream statm("/proc/self/statm");
    std::uint64_t size = 0;
    std::uint64_t resident = 0;
    std::uint64_t shared = 0;
    if (!(statm >> size >> resident >> shared)) {
        return std::nullopt;
    }
    const auto page = static_cast<std::uint64_t>(::sysconf(_SC_PAGESIZE));
    return ProcessMemory{(resident - std::min(resident, shared)) * page, shared * page};
#else
    return std::nullopt;
#endif
}

} // namespace ulsp::session
