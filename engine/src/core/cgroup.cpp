#include "engine/core/cgroup.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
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

/// A line of mountinfo: the directory `root` of a filesystem stands at `at`, on what `parent`
/// mounted.
struct Mount {
    std::string_view id;
    std::string_view parent;
    std::string root;
    std::string at;
    std::string_view type;
    std::string_view options;
};

std::vector<Mount> mounts_in(std::string_view mountinfo) {
    std::vector<Mount> out;
    while (!mountinfo.empty()) {
        // 31 23 0:28 /job /sys/fs/cgroup/memory rw,nosuid shared:9 - cgroup cgroup rw,memory
        std::string_view line = next_field(mountinfo, '\n');
        const std::size_t dash = line.find(" - ");
        if (dash == std::string_view::npos) {
            continue;
        }
        std::string_view filesystem = line.substr(dash + 3);
        Mount mount;
        mount.id = next_field(line, ' ');
        mount.parent = next_field(line, ' ');
        next_field(line, ' '); // its device
        mount.root = unescaped(next_field(line, ' '));
        mount.at = unescaped(next_field(line, ' '));
        mount.type = next_field(filesystem, ' ');
        next_field(filesystem, ' '); // its source
        mount.options = filesystem;
        out.push_back(std::move(mount));
    }
    return out;
}

/// Whether the path `dir` leads into `mount`, which stands there or above. A path goes on in
/// whatever is mounted where it comes by, so another mount may take it elsewhere: on `dir` or above
/// it, and before it comes to this one. Not what is mounted over "/": a path begins below that.
bool seen(const std::vector<Mount>& mounts, const Mount& mount, std::string_view dir) {
    const Mount* in = &mount;
    std::string_view onward;
    // No path goes through more mounts than there are, whatever the text says of their parents.
    for (std::size_t left = mounts.size(); in != nullptr && left > 0; --left) {
        const auto takes = [&](const Mount& other) {
            return other.parent == in->id && other.at != onward && dir.starts_with(other.at) &&
                   (dir.size() == other.at.size() || dir[other.at.size()] == '/');
        };
        if (std::any_of(mounts.begin(), mounts.end(), takes)) {
            return false;
        }
        dir = onward = in->at;
        const auto below = std::find_if(mounts.begin(), mounts.end(),
                                        [&](const Mount& other) { return other.id == in->parent; });
        in = below == mounts.end() ? nullptr : &*below;
    }
    return true;
}

/// The directories whose limits hold for this process, by the version of their files.
struct Levels {
    std::vector<fs::path> v1;
    std::vector<fs::path> v2;
};

/// Of each mount that has `controller`, the directory of this process's group and each above it,
/// but for those that another mount hides. A level without the file (the root never has one) sets
/// no limit of its own.
Levels levels(const fs::path& system, std::string_view controller) {
    Levels out;
    const std::string groups = read_text(system / "proc/self/cgroup").value_or("");
    const std::string mountinfo = read_text(system / "proc/self/mountinfo").value_or("");
    const std::vector<Mount> mounts = mounts_in(mountinfo);
    for (const Mount& mount : mounts) {
        const bool v2 = mount.type == "cgroup2";
        if (!v2 && mount.type != "cgroup") {
            continue;
        }
        const auto group = own_group(groups, v2, controller);
        if (!group || (!v2 && !lists(mount.options, controller))) {
            continue;
        }
        const auto way = way_down(mount.root, *group);
        if (!way) {
            continue;
        }
        auto& dirs = v2 ? out.v2 : out.v1;
        std::string dir = mount.at;
        const auto add = [&] {
            if (seen(mounts, mount, dir)) {
                dirs.push_back(system / fs::path(dir).relative_path());
            }
        };
        add();
        for (const fs::path& part : *way) {
            dir += '/' + part.string();
            add();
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

/// The bytes that `text`, of the file `name` of a memory cgroup, allows; nullopt when it sets no
/// limit.
std::optional<std::uint64_t> memory_limit(std::string_view text, std::string_view name) {
    if (text == "max") {
        return std::nullopt;
    }
    std::uint64_t bytes = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), bytes);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        throw ConfigError("core::cgroup_memory_limit",
                          "cgroup " + std::string(name) + " reads '" + std::string(text) +
                              "', expected '<bytes|max>'",
                          "report the kernel version; set ULSP_MEMORY_BUDGET meanwhile");
    }
    return bytes < unlimited ? std::optional(bytes) : std::nullopt;
}

/// The same of the file itself; nullopt too when it is not there.
std::optional<std::uint64_t> memory_limit_in(const fs::path& file) {
    return memory_limit(read_text(file).value_or("max"), file.filename().string());
}

/// The least limit of a group of v1 and of all above it, as the kernel has them: those that are not
/// mounted here too. nullopt when `stat`, its memory.stat, does not say it, or there is none.
std::optional<std::uint64_t> hierarchical_limit_in(const fs::path& stat) {
    const std::string text = read_text(stat).value_or("");
    std::string_view rest = text;
    while (!rest.empty()) {
        std::string_view line = next_field(rest, '\n');
        if (next_field(line, ' ') == "hierarchical_memory_limit") {
            return memory_limit(line, "memory.stat");
        }
    }
    return std::nullopt;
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
        tighten(tightest, hierarchical_limit_in(dir / "memory.stat"));
    }
    return tightest;
}

} // namespace ulsp::core
