#include "engine/daemon/footprint.hpp"

#include "engine/core/error.hpp"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

// mimalloc's collect, when mimalloc is linked in as the allocator (cli/: the
// release `ulsp` binary); null in sanitizer builds, where it is not.
#if defined(__GNUC__) && !defined(_WIN32)
extern "C" void mi_collect(bool force) noexcept __attribute__((weak));
#endif

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;

std::uint64_t number(std::string_view key, std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
        value.remove_prefix(1);
    }
    std::uint64_t n = 0;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
    if (ec != std::errc{} || end == value.data()) {
        throw core::ConfigError("daemon::parse_proc_status",
                                std::string(key) + " reads '" + std::string(value) +
                                    "', expected a number",
                                "report the kernel version");
    }
    return n;
}

#if defined(__linux__)
std::optional<std::string> read_text(const fs::path& file) {
    std::ifstream in(file);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
#endif

} // namespace

Footprint parse_proc_status(std::string_view status) {
    constexpr std::uint64_t kib = 1024;
    Footprint f;
    while (!status.empty()) {
        const auto newline = status.find('\n');
        const std::string_view line = status.substr(0, newline);
        status.remove_prefix(newline == std::string_view::npos ? status.size() : newline + 1);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        const std::string_view key = line.substr(0, colon);
        const std::string_view value = line.substr(colon + 1);
        if (key == "Threads") {
            f.threads = static_cast<std::size_t>(number(key, value));
        } else if (key == "RssAnon") {
            f.anon_rss = number(key, value) * kib;
        } else if (key == "RssFile" || key == "RssShmem") {
            f.mapped_rss += number(key, value) * kib;
        } else if (key == "voluntary_ctxt_switches" || key == "nonvoluntary_ctxt_switches") {
            f.context_switches += number(key, value);
        }
    }
    return f;
}

std::optional<Footprint> read_footprint(const fs::path& proc_dir) {
#if defined(__linux__)
    const auto status = read_text(proc_dir / "status");
    if (!status) {
        return std::nullopt;
    }
    Footprint f = parse_proc_status(*status);
    std::error_code ec;
    std::uint64_t switches = 0;
    for (const auto& task : fs::directory_iterator(proc_dir / "task", ec)) {
        if (const auto text = read_text(task.path() / "status")) {
            switches += parse_proc_status(*text).context_switches; // a thread may just have exited
        }
    }
    if (!ec) {
        f.context_switches = switches;
    }
    return f;
#else
    (void)proc_dir;
    return std::nullopt;
#endif
}

void release_memory() noexcept {
#if defined(__GNUC__) && !defined(_WIN32)
    if (mi_collect != nullptr) {
        mi_collect(true);
    }
#endif
#if defined(__GLIBC__)
    ::malloc_trim(0);
#endif
}

} // namespace ulsp::daemon
