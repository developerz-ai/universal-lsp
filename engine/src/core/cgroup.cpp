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

namespace fs = std::filesystem;

/// v1 says "no limit" by the most whole pages a signed 64-bit number of bytes can hold.
constexpr std::uint64_t unlimited = std::uint64_t{1} << 62;

/// What `path` holds, without the line break at its end; nullopt when it cannot be read. A space
/// there may be the last letter of a group's name.
std::optional<std::string> read_text(const fs::path& path) {
    std::ifstream in(path);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream out;
    out << in.rdbuf();
    std::string text = out.str();
    while (text.ends_with('\n')) {
        text.pop_back();
    }
    return text;
}

/// Cuts what is before the next `separator` off `rest`, and that with it.
std::string_view next_field(std::string_view& rest, char separator) {
    const std::size_t end = std::min(rest.find(separator), rest.size());
    const std::string_view field = rest.substr(0, end);
    rest.remove_prefix(std::min(end + 1, rest.size()));
    return field;
}

bool lists(std::string_view names, std::string_view name) {
    while (!names.empty()) {
        if (next_field(names, ',') == name) {
            return true;
        }
    }
    return false;
}

/// mountinfo writes a space, a tab, a line break and a backslash of a path as `\` and three
/// octal digits.
std::string unescaped(std::string_view path) {
    constexpr std::size_t escape = 4;
    std::string out;
    while (!path.empty()) {
        unsigned code = 0;
        const char* const digits = path.data() + 1;
        if (path.front() == '\\' && path.size() >= escape &&
            std::from_chars(digits, digits + 3, code, 8).ptr == digits + 3) {
            out += static_cast<char>(code);
            path.remove_prefix(escape);
        } else {
            out += path.front();
            path.remove_prefix(1);
        }
    }
    return out;
}

/// This process's group in the tree of v2, or in the one of v1 that has `controller`. A name may
/// have a colon: only the first two separate the fields (`4:cpu,cpuacct:/job`, `0::/job`).
std::optional<std::string_view> own_group(std::string_view proc_self_cgroup, bool v2,
                                          std::string_view controller) {
    while (!proc_self_cgroup.empty()) {
        std::string_view group = next_field(proc_self_cgroup, '\n');
        const std::string_view tree = next_field(group, ':');
        const std::string_view controllers = next_field(group, ':');
        if (v2 ? tree == "0" && controllers.empty() : lists(controllers, controller)) {
            return group;
        }
    }
    return std::nullopt;
}

/// The names from the group `root`, which stands at a mount point, down to `group`; nullopt when
/// that is not in it. Both are seen from this process's namespace, where what is above or beside
/// its root begins with "/..".
std::optional<fs::path> way_down(std::string_view root, std::string_view group) {
    std::string_view above = root;
    while (above.starts_with("/..")) {
        above.remove_prefix(3);
    }
    if (root == "/") {
        root = {};
    }
    if (group.starts_with(root) && (group.size() == root.size() || group[root.size()] == '/')) {
        const fs::path way = fs::path(group.substr(root.size())).relative_path();
        const bool leaves =
            std::any_of(way.begin(), way.end(), [](const fs::path& part) { return part == ".."; });
        return leaves ? std::nullopt : std::optional(way);
    }
    // A group above this process's namespace: its limits hold here, and by which child of it the
    // way goes on nobody says.
    return above.empty() ? std::optional(fs::path()) : std::nullopt;
}

/// The directories whose limits hold for this process, by the version of their files.
struct Levels {
    std::vector<fs::path> v1;
    std::vector<fs::path> v2;
};

/// `line` of mountinfo from the root of what is mounted on: that, and where.
std::string_view from_root(std::string_view line) {
    for (int skipped = 0; skipped < 3; ++skipped) {
        next_field(line, ' ');
    }
    return line;
}

/// Whether one of the mounts in `later` lies over `at`: what is mounted last at a place is what is
/// seen there.
bool covered(std::string_view at, std::string_view later) {
    while (!later.empty()) {
        std::string_view line = from_root(next_field(later, '\n'));
        next_field(line, ' ');
        if (next_field(line, ' ') == at) {
            return true;
        }
    }
    return false;
}

/// Of each mount that has `controller`, the directory of this process's group and each above it. A
/// level without the file (the root never has one) sets no limit of its own.
Levels levels(const fs::path& system, std::string_view controller) {
    Levels out;
    const std::string groups = read_text(system / "proc/self/cgroup").value_or("");
    const std::string mounts = read_text(system / "proc/self/mountinfo").value_or("");
    std::string_view rest = mounts;
    while (!rest.empty()) {
        // 31 23 0:28 /job /sys/fs/cgroup/memory rw,nosuid shared:9 - cgroup cgroup rw,memory
        std::string_view line = next_field(rest, '\n');
        const std::size_t dash = line.find(" - ");
        if (dash == std::string_view::npos) {
            continue;
        }
        std::string_view filesystem = line.substr(dash + 3);
        const std::string_view type = next_field(filesystem, ' ');
        const bool v2 = type == "cgroup2";
        if (!v2 && type != "cgroup") {
            continue;
        }
        next_field(filesystem, ' '); // its source
        const auto group = own_group(groups, v2, controller);
        if (!group || (!v2 && !lists(filesystem, controller))) {
            continue;
        }
        line = from_root(line);
        const std::string root = unescaped(next_field(line, ' '));
        const std::string_view place = next_field(line, ' ');
        const auto way = way_down(root, *group);
        if (!way || covered(place, rest)) {
            continue;
        }
        const fs::path at = unescaped(place);
        auto& dirs = v2 ? out.v2 : out.v1;
        dirs.push_back(system / at.relative_path());
        for (const fs::path& part : *way) {
            dirs.push_back(dirs.back() / part);
        }
    }
    return out;
}

/// The least of the limits read so far.
template <class Limit>
void tighten(std::optional<Limit>& tightest, const std::optional<Limit>& limit) {
    if (limit) {
        tightest = tightest ? std::min(*tightest, *limit) : *limit;
    }
}

/// The bytes a file of a memory cgroup allows; nullopt when it is not there or sets no limit.
std::optional<std::uint64_t> memory_limit_in(const fs::path& file) {
    const std::string text = read_text(file).value_or("max");
    if (text == "max") {
        return std::nullopt;
    }
    std::uint64_t bytes = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), bytes);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        throw ConfigError("core::cgroup_memory_limit",
                          "cgroup " + file.filename().string() + " reads '" + text +
                              "', expected '<bytes|max>'",
                          "report the kernel version; set ULSP_MEMORY_BUDGET meanwhile");
    }
    return bytes < unlimited ? std::optional(bytes) : std::nullopt;
}

} // namespace

std::optional<unsigned> parse_cgroup_cpu_max(std::string_view contents) {
    while (contents.ends_with('\n') || contents.ends_with(' ')) {
        contents.remove_suffix(1);
    }
    const auto bad = [&] {
        return ConfigError("core::parse_cgroup_cpu_max",
                           "the cgroup's CPU limit reads '" + std::string(contents) +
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

std::optional<unsigned> cgroup_cpu_limit(const fs::path& system) {
    std::optional<unsigned> tightest;
    const Levels all = levels(system, "cpu");
    for (const fs::path& dir : all.v2) {
        if (const auto max = read_text(dir / "cpu.max")) {
            tighten(tightest, parse_cgroup_cpu_max(*max));
        }
    }
    for (const fs::path& dir : all.v1) {
        const auto quota = read_text(dir / "cpu.cfs_quota_us");
        const auto period = read_text(dir / "cpu.cfs_period_us");
        if (quota && period && *quota != "-1") {
            tighten(tightest, parse_cgroup_cpu_max(*quota + " " + *period));
        }
    }
    return tightest;
}

std::optional<std::uint64_t> cgroup_memory_limit(const fs::path& system) {
    std::optional<std::uint64_t> tightest;
    const Levels all = levels(system, "memory");
    for (const fs::path& dir : all.v2) {
        tighten(tightest, memory_limit_in(dir / "memory.max"));
        tighten(tightest, memory_limit_in(dir / "memory.high"));
    }
    for (const fs::path& dir : all.v1) {
        tighten(tightest, memory_limit_in(dir / "memory.limit_in_bytes"));
    }
    return tightest;
}

} // namespace ulsp::core
