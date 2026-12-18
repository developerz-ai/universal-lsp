#include "engine/crash/files.hpp"

#include "crash/fields.hpp"
#include "crash/record.hpp"
#include "engine/core/owned_file.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <iterator>

namespace ulsp::crash {
namespace {

namespace fs = std::filesystem;

/// Twice what a handler writes at most.
constexpr std::size_t max_file_bytes = std::size_t{16} << 10;

/// The file naming the newest crash `new_crash_notice` has told of.
constexpr const char* told_file = "told";

/// `crash-<unix seconds>-<pid>.txt`: the seconds have ten digits until the year
/// 2286, so names sort by age.
bool is_crash_name(const std::string& name) {
    return name.starts_with("crash-") && name.ends_with(".txt") && name.size() < 64 &&
           std::ranges::all_of(name, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
           });
}

/// The crash files in `dir`, newest first: regular files only.
std::vector<std::string> crash_names(const core::OwnedDir& dir) {
    std::vector<std::string> names = dir.regular_files();
    std::erase_if(names, [](const std::string& name) { return !is_crash_name(name); });
    std::ranges::sort(names, std::ranges::greater{});
    return names;
}

bool is_frame(std::string_view text) {
    std::uint64_t address = 0;
    return text == "outside" ||
           (text.starts_with("0x") && text.size() > 2 &&
            std::from_chars(text.data() + 2, text.data() + text.size(), address, 16).ptr ==
                text.data() + text.size());
}

/// "" for anything but a regular file: a link, or a FIFO nobody writes to.
std::string read_text(const core::OwnedDir& dir, std::string_view name) {
    return dir.read(name, max_file_bytes).value_or("");
}

} // namespace

fs::path crash_dir(const fs::path& state_dir) {
    return state_dir / "crashes";
}

std::string_view CrashFile::field(std::string_view key) const noexcept {
    const auto it = std::ranges::find(fields, key, &std::pair<std::string, std::string>::first);
    return it == fields.end() ? std::string_view{} : std::string_view(it->second);
}

CrashFile parse_crash_file(std::string name, std::string_view text) {
    CrashFile out;
    out.name = std::move(name);
    while (!text.empty()) {
        const auto end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.ends_with('\r')) { // a file that went through Windows text tools
            line.remove_suffix(1);
        }
        if (line.starts_with("  ")) {
            if (is_frame(line.substr(2)) && out.frames.size() < detail::max_frames) {
                out.frames.emplace_back(line.substr(2));
            }
            continue;
        }
        const auto colon = line.find(": ");
        if (colon == std::string_view::npos) {
            continue; // the first line, "frames:", "end"
        }
        const auto key = line.substr(0, colon);
        const auto value = line.substr(colon + 2);
        if (detail::well_formed(key, value) && out.field(key).empty()) {
            out.fields.emplace_back(key, value);
        }
    }
    return out;
}

// Every one of these opens the directory once, as the handlers make it (ours,
// writable by nobody else, not a link: core::OwnedDir), and works through that
// handle: a crash directory swapped for a link reads, prunes and tells nothing.

std::vector<CrashFile> read_crash_files(const fs::path& dir) {
    std::vector<CrashFile> out;
    const auto owned = core::OwnedDir::open(dir);
    if (!owned) {
        return out;
    }
    for (auto& name : crash_names(*owned)) {
        const auto text = read_text(*owned, name);
        out.push_back(parse_crash_file(std::move(name), text));
    }
    return out;
}

void prune_crash_files(const fs::path& dir) noexcept {
    try {
        const auto owned = core::OwnedDir::open(dir);
        if (!owned) {
            return;
        }
        const auto names = crash_names(*owned);
        for (std::size_t i = max_crash_files; i < names.size(); ++i) {
            owned->remove(names[i]);
        }
    } catch (const std::exception&) {
        return; // no memory to list ten names: pruned at the next start
    }
}

std::optional<std::string> new_crash_notice(const fs::path& dir) noexcept {
    try {
        const auto owned = core::OwnedDir::open(dir);
        if (!owned) {
            return std::nullopt;
        }
        const auto names = crash_names(*owned);
        if (names.empty() || read_text(*owned, told_file) == names.front()) {
            return std::nullopt;
        }
        owned->replace(told_file, names.front());
        const auto crash = parse_crash_file(names.front(), read_text(*owned, names.front()));
        std::string out = "note: ulsp crashed at " + std::string(crash.field("time"));
        out.append(" (").append(crash.field("signal")).append(", ");
        out.append(crash.field("process")).append("); `ulsp report` packs it for a bug report");
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace ulsp::crash
