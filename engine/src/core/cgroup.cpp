#include "engine/core/cgroup.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace ulsp::core {
namespace {

constexpr const char* mounted_at = "/sys/fs/cgroup";

std::optional<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Empty off Linux.
std::string own_cgroup() {
    return read_text("/proc/self/cgroup").value_or("");
}

std::string_view without_newline(std::string_view contents) {
    while (!contents.empty() && (contents.back() == '\n' || contents.back() == ' ')) {
        contents.remove_suffix(1);
    }
    return contents;
}

/// The directories whose limits hold for this process: its cgroup's, and each above it up to
/// `cgroup_root`. A level without the file (the root never has one) sets no limit of its own.
std::vector<std::filesystem::path> levels(const std::filesystem::path& cgroup_root,
                                          std::string_view proc_self_cgroup) {
    std::optional<std::string_view> relative;
    while (!proc_self_cgroup.empty() && !relative) {
        const auto newline = proc_self_cgroup.find('\n');
        const std::string_view line = proc_self_cgroup.substr(0, newline);
        if (line.starts_with("0::")) {
            relative = line.substr(3);
        }
        proc_self_cgroup.remove_prefix(newline == std::string_view::npos ? proc_self_cgroup.size()
                                                                         : newline + 1);
    }
    // A cgroup outside this namespace's root reads as "/../..": not under
    // `cgroup_root`, so there is nothing here to read.
    if (!relative) {
        return {};
    }
    while (relative->starts_with('/')) {
        relative->remove_prefix(1);
    }
    std::vector<std::filesystem::path> out{cgroup_root};
    for (const auto& part : std::filesystem::path(*relative)) {
        if (part == "..") {
            return {};
        }
        if (!part.empty()) {
            out.push_back(out.back() / part);
        }
    }
    return out;
}

} // namespace

std::optional<unsigned> parse_cgroup_cpu_max(std::string_view contents) {
    contents = without_newline(contents);
    const auto bad = [&] {
        return ConfigError("core::parse_cgroup_cpu_max",
                           "cgroup cpu.max reads '" + std::string(contents) +
                               "', expected '<quota|max> <period>'",
                           "report the kernel version; set ULSP_MAX_THREADS meanwhile");
    };
    const auto space = contents.find(' ');
    if (space == std::string_view::npos) {
        throw bad();
    }
    const std::string_view quota_text = contents.substr(0, space);
    const std::string_view period_text = contents.substr(space + 1);
    const auto parse = [&](std::string_view text) {
        std::uint64_t value = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc{} || end != text.data() + text.size()) {
            throw bad();
        }
        return value;
    };
    const std::uint64_t period = parse(period_text);
    if (period == 0) {
        throw bad();
    }
    if (quota_text == "max") {
        return std::nullopt;
    }
    const std::uint64_t cpus = (parse(quota_text) + period - 1) / period;
    return static_cast<unsigned>(std::clamp<std::uint64_t>(cpus, 1, 1U << 16U));
}

std::optional<unsigned> cgroup_cpu_limit(const std::filesystem::path& cgroup_root,
                                         std::string_view proc_self_cgroup) {
    std::optional<unsigned> tightest;
    for (const auto& dir : levels(cgroup_root, proc_self_cgroup)) {
        if (const auto max = read_text(dir / "cpu.max")) {
            if (const auto cpus = parse_cgroup_cpu_max(*max)) {
                tightest = tightest ? std::min(*tightest, *cpus) : *cpus;
            }
        }
    }
    return tightest;
}

std::optional<unsigned> cgroup_cpu_limit() {
    return cgroup_cpu_limit(mounted_at, own_cgroup());
}

std::optional<std::uint64_t> cgroup_memory_limit(const std::filesystem::path& cgroup_root,
                                                 std::string_view proc_self_cgroup) {
    std::optional<std::uint64_t> tightest;
    for (const auto& dir : levels(cgroup_root, proc_self_cgroup)) {
        for (const char* name : {"memory.max", "memory.high"}) {
            const std::string contents = read_text(dir / name).value_or("max");
            const auto text = without_newline(contents);
            if (text == "max") {
                continue;
            }
            std::uint64_t bytes = 0;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), bytes);
            if (ec != std::errc{} || end != text.data() + text.size()) {
                throw ConfigError("core::cgroup_memory_limit",
                                  "cgroup " + std::string(name) + " reads '" + std::string(text) +
                                      "', expected '<bytes|max>'",
                                  "report the kernel version; set ULSP_MEMORY_BUDGET meanwhile");
            }
            tightest = tightest ? std::min(*tightest, bytes) : bytes;
        }
    }
    return tightest;
}

std::optional<std::uint64_t> cgroup_memory_limit() {
    return cgroup_memory_limit(mounted_at, own_cgroup());
}

} // namespace ulsp::core
