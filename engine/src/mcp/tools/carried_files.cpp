#include "mcp/tools/carried_files.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/edit/closed_places.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

/// What one call moves at most: more is a tree of data, which no import is about.
constexpr std::size_t most_files = 5000;
constexpr std::uintmax_t most_bytes = std::uintmax_t{64} << 20U;

/// `src/till.js` for the declarations at `src/till.d.ts`; empty: they are of no script beside.
std::string script_of(const indexer::IndexSnapshot& snap, const std::string& declarations) {
    if (declarations.ends_with(".pyi")) {
        const auto module = declarations.substr(0, declarations.size() - 1);
        return snap.file_index(module) ? module : std::string{};
    }
    const auto dot = declarations.rfind(".d.");
    if (dot == std::string::npos) {
        return {};
    }
    for (const std::string_view ending : {".js", ".jsx", ".mjs", ".cjs"}) {
        auto script = declarations.substr(0, dot) + std::string(ending);
        if (edit::declarations_of(script) == declarations && snap.file_index(script)) {
            return script;
        }
    }
    return {};
}

bool carry_file(const ToolEnv& env, CarriedFiles& out, std::uint32_t file, render::Frame& f) {
    const auto& snap = *env.snap;
    const auto move = out.moves.front();
    out.files.push_back({move.from, file});
    if (snap.files()[file]->is_config()) {
        f = move_refused(move.from + " says something of every file below where it stands",
                         "move the directory it is of, or edit it");
        return false;
    }
    if (const auto script = script_of(snap, move.from); !script.empty()) {
        f = move_refused(move.from + " has the declarations of " + script + ", which stays",
                         "move " + script + ": they go along");
        return false;
    }
    const auto declarations = edit::declarations_of(move.from);
    const auto now = edit::declarations_of(move.to);
    if (const auto beside = snap.file_index(declarations); beside && !now.empty()) {
        // Before it: a call that is stopped between has the script to go on from.
        out.files.insert(out.files.begin(), Carried{declarations, *beside});
        out.moves.push_back({declarations, now});
    }
    return true;
}

bool carry_directory(const ToolEnv& env, CarriedFiles& out, render::Frame& f) {
    const auto move = out.moves.front();
    const auto on_disk = [&](std::string_view path) {
        return env.root / core::path_from_utf8(path);
    };
    std::error_code ec;
    std::uintmax_t bytes = 0;
    const auto options = fs::directory_options::none; // a link is not followed
    for (fs::recursive_directory_iterator each(on_disk(move.from), options, ec), end;
         !ec && each != end; each.increment(ec)) {
        const auto path = core::path_to_utf8(each->path().lexically_relative(env.root));
        const auto kind = kind_on_disk(each->path());
        if (kind == fs::file_type::directory && edit::is_staging(each->path().filename())) {
            each.disable_recursion_pending(); // of an edit that was stopped
            continue;
        }
        const bool kept = !edit::repository_data(last_name(path)).empty();
        if (kind == fs::file_type::directory && !kept) {
            out.directories.push_back({each->path(), on_disk(edit::path_after({move}, path))});
            continue;
        }
        if (kind != fs::file_type::regular || kept) {
            f = move_refused(path + (kept ? " is version control's own, and is not moved"
                                     : kind == fs::file_type::symlink
                                         ? " is a symbolic link, whose path may be read from "
                                           "where it stands"
                                         : " is no file that can be moved with the directory"),
                             "move the directories beside it, or it by itself");
            return false;
        }
        const auto size = each->file_size(ec);
        if (ec) {
            break; // gone since it was listed: no number, and the next step would clear the error
        }
        bytes += size;
        const auto file = env.snap->file_index(path);
        out.files.push_back({path, file.value_or(indexer::kNoIndex)});
        if (out.files.size() > most_files || bytes > most_bytes) {
            f = move_refused(move.from + " holds more than " + std::to_string(most_files) +
                                 " files or " + std::to_string(most_bytes >> 20U) + " MiB",
                             "move what is code in it, a directory at a time");
            return false;
        }
    }
    if (ec) {
        f = move_refused(move.from + " cannot be read to its end: " + ec.message(),
                         "check that its directories can be read");
        return false;
    }
    std::ranges::sort(out.files, {}, &Carried::from);
    std::ranges::reverse(out.directories); // the deepest first: a parent was listed before
    out.directories.push_back({on_disk(move.from), on_disk(move.to)});
    for (const auto& each : out.files) {
        const auto to = edit::path_after({move}, each.from);
        if (to != each.from && std::ranges::binary_search(out.files, to, {}, &Carried::from)) {
            f = move_refused(to + " is to be moved itself, and " + each.from +
                                 " would go where it is",
                             "move them one after the other");
            return false;
        }
    }
    return true;
}

} // namespace

std::string_view last_name(std::string_view path) {
    return path.substr(path.rfind('/') + 1); // npos + 1 is 0
}

fs::file_type kind_on_disk(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type();
}

render::Frame move_refused(std::string summary, std::string fix) {
    render::Frame f;
    f.status = "refused";
    f.summary = std::move(summary) + "; nothing was written";
    f.body = "fix: " + std::move(fix) + "\n";
    return f;
}

std::optional<CarriedFiles> carried_files(const ToolEnv& env, const edit::PathMove& move,
                                          render::Frame& f) {
    CarriedFiles out{{move}, {}, {}};
    const auto file = env.snap->file_index(move.from);
    const bool goes = file ? carry_file(env, out, *file, f) : carry_directory(env, out, f);
    return goes ? std::optional(std::move(out)) : std::nullopt;
}

} // namespace ulsp::mcp::detail
