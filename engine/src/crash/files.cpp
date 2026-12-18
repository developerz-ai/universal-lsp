#include "engine/crash/files.hpp"

#include "crash/record.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace ulsp::crash {
namespace {

namespace fs = std::filesystem;

/// Twice what a handler writes at most.
constexpr std::size_t max_file_bytes = std::size_t{16} << 10;

/// The file naming the newest crash `new_crash_notice` has told of.
constexpr const char* told_file = "told";

/// Every key write_head writes.
constexpr std::array<std::string_view, 17> keys{
    "version", "commit", "build",     "platform",  "time",    "uptime_ms",
    "signal",  "fault",  "exception", "thrown_at", "message", "process",
    "verb",    "thread", "request",   "language",  "frames"};

/// `crash-<unix seconds>-<pid>.txt`: the seconds have ten digits until the year
/// 2286, so names sort by age.
bool is_crash_name(const std::string& name) {
    return name.starts_with("crash-") && name.ends_with(".txt") && name.size() < 64 &&
           std::ranges::all_of(name, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
           });
}

/// Newest first.
std::vector<std::string> crash_names(const fs::path& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        auto name = it->path().filename().string();
        if (is_crash_name(name)) {
            names.push_back(std::move(name));
        }
    }
    std::ranges::sort(names, std::ranges::greater{});
    return names;
}

bool plain(std::string_view value) {
    constexpr std::string_view marks = " _.,:;()<>*&+/=-#{}[]~$";
    return std::ranges::all_of(value, [&](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               marks.find(c) != std::string_view::npos;
    });
}

bool is_frame(std::string_view text) {
    std::uint64_t address = 0;
    return text == "outside" ||
           (text.starts_with("0x") && text.size() > 2 &&
            std::from_chars(text.data() + 2, text.data() + text.size(), address, 16).ptr ==
                text.data() + text.size());
}

std::string read_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string text(max_file_bytes, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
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
        if (std::ranges::find(keys, key) != keys.end() && plain(value) && out.field(key).empty()) {
            out.fields.emplace_back(key, value);
        }
    }
    return out;
}

std::vector<CrashFile> read_crash_files(const fs::path& dir) {
    std::vector<CrashFile> out;
    for (auto& name : crash_names(dir)) {
        const auto text = read_text(dir / name);
        out.push_back(parse_crash_file(std::move(name), text));
    }
    return out;
}

void prune_crash_files(const fs::path& dir) noexcept {
    try {
        const auto names = crash_names(dir);
        for (std::size_t i = max_crash_files; i < names.size(); ++i) {
            std::error_code ignored; // another process may have pruned it
            fs::remove(dir / names[i], ignored);
        }
    } catch (const std::exception&) {
        return; // no memory to list ten names: pruned at the next start
    }
}

std::optional<std::string> new_crash_notice(const fs::path& dir) noexcept {
    try {
        const auto names = crash_names(dir);
        if (names.empty() || read_text(dir / told_file) == names.front()) {
            return std::nullopt;
        }
        std::ofstream(dir / told_file, std::ios::binary | std::ios::trunc) << names.front();
        const auto crash = parse_crash_file(names.front(), read_text(dir / names.front()));
        std::string out = "note: ulsp crashed at " + std::string(crash.field("time"));
        out.append(" (").append(crash.field("signal")).append(", ");
        out.append(crash.field("process")).append("); `ulsp report` packs it for a bug report");
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace ulsp::crash
