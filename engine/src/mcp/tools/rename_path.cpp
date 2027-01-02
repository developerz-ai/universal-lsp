#include "mcp/tools/rename_path.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/closed_places.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/index/path_scope.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/carried_files.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/move_path.hpp"
#include "mcp/tools/stopped_move.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

namespace fs = std::filesystem;

/// How the index has the directory `path`, where the disk takes this spelling for it; else empty.
/// The disk is asked: on most of Linux `App` is another directory than `app`.
std::string other_spelling(const indexer::IndexSnapshot& snap, const fs::path& root,
                           std::string_view path) {
    const auto low = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    std::string found;
    std::string_view asked; // the one before: files of one directory follow each other
    for (const auto& file : snap.files()) {
        const std::string_view its = file->path;
        if (its.size() <= path.size() || its[path.size()] != '/') {
            continue;
        }
        const auto dir = its.substr(0, path.size());
        if (dir == path) {
            return {};
        }
        if (dir != asked && std::ranges::equal(dir, path, {}, low, low)) {
            asked = dir;
            std::error_code ignored; // then it is none that anybody can enter
            if (fs::equivalent(root / core::path_from_utf8(dir), root / core::path_from_utf8(path),
                               ignored)) {
                found = dir;
            }
        }
    }
    return found;
}

/// Whether the workspace's root has an entry of this very spelling, whatever else the disk takes
/// `name` for.
bool is_in_the_root(const fs::path& root, std::string_view name) {
    std::error_code ec; // what cannot be listed is asked about: it is there
    for (fs::directory_iterator each(root, ec), end; !ec && each != end; each.increment(ec)) {
        if (core::path_to_utf8(each->path().filename()) == name) {
            return true;
        }
    }
    return static_cast<bool>(ec);
}

/// What one word is that names an entry of the root.
enum class Entry : std::uint8_t { directory, file, file_not_indexed };

/// `handle` is the name of `symbols` and of a file or directory in the root: which one is meant
/// decides what is written all over the project.
render::Frame path_or_symbol(const ToolEnv& env, const std::string& handle, Entry entry,
                             const std::vector<indexer::Row>& symbols) {
    constexpr std::size_t offered = 3;
    const auto& snap = *env.snap;
    const std::string what = entry == Entry::directory ? "directory" : "file";
    const bool moves = entry != Entry::file_not_indexed;
    auto f = move_refused("\"" + handle + "\" is a " + what + " and the name of " +
                              core::counted(symbols.size(), "symbol"),
                          moves ? "say which: the path with ./ before it, or the handle of the "
                                  "symbol"
                                : "if the symbol is meant, name it by its handle");
    f.body += "- " + what + " ./" + handle +
              (moves ? "" : ", which is not indexed: `git mv` moves it") + "\n" +
              first_of(symbols.size(), [&](std::size_t i) {
                  return "- " + node_line(snap, snap.row_node(symbols[i])) + "\n";
              });
    const auto again = env.call.without("apply");
    if (moves) {
        f.next.push_back(again.with("handle", render::quote("./" + handle)));
    }
    for (std::size_t i = 0; i < std::min(symbols.size(), offered); ++i) {
        f.next.push_back(
            again.with("handle", render::quote(indexer::symbol_handle(snap, symbols[i]))));
    }
    return f;
}

/// `asked`, as the caller wrote it, is no path of the workspace.
render::Frame not_below(std::string_view asked) {
    return move_refused("\"" + core::visible(asked) + "\" " +
                            std::string(indexer::why_not_below(asked)),
                        "name a file or a directory of it");
}

/// The refusal of a move from or to where nobody moves anything; nullopt: both are open.
std::optional<render::Frame> closed(const ToolEnv& env, const std::optional<std::string>& from,
                                    const std::optional<std::string>& to) {
    for (const auto* path : {&from, &to}) {
        if (auto why = *path ? edit::closed_place(env.root, **path) : std::string{}; !why.empty()) {
            return move_refused(std::move(why), "name a path of the project's own files");
        }
    }
    return std::nullopt;
}

std::optional<render::Frame> path_renamed(const ToolEnv& env, const PathRename& asked,
                                          LeftStagings& left) {
    if (asked.from.starts_with('#')) {
        return std::nullopt;
    }
    const auto& snap = *env.snap;
    const auto from = indexer::path_below(env.root, asked.from);
    const bool slashed = asked.to.find('/') != std::string::npos;
    if (!from) {
        return slashed ? std::optional(not_below(asked.from)) : std::nullopt;
    }
    // One word is a symbol's name as well as a path in the root: what is there says which.
    const bool word = !slashed && asked.from.find('/') == std::string::npos;
    const auto symbols =
        word ? lookup(snap, asked.from, indexer::Spelling::exact) : std::vector<indexer::Row>{};
    const auto kind = kind_on_disk(env.root / core::path_from_utf8(*from));
    const bool file = snap.file_index(*from).has_value();
    const bool directory = !file && kind == fs::file_type::directory;
    if (!symbols.empty()) {
        // A disk that takes `Till` for `till` has nothing of the name for that.
        const bool loose = !file && !directory && kind != fs::file_type::not_found &&
                           is_in_the_root(env.root, *from);
        const bool both =
            file || loose || (directory && other_spelling(snap, env.root, *from).empty());
        return both ? std::optional(path_or_symbol(env, *from,
                                                   directory ? Entry::directory
                                                   : loose   ? Entry::file_not_indexed
                                                             : Entry::file,
                                                   symbols))
                    : std::nullopt;
    }
    auto to = indexer::path_below(env.root, asked.to);
    // The directory it goes into, under its own name: of the call that goes on from one that was
    // stopped as well.
    const bool into = to && (asked.to.ends_with('/') || to->empty());
    if (into && !from->empty()) {
        *to += (to->empty() ? "" : "/") + std::string(last_name(*from));
    }
    // Else it is a symbol's name, as `src/a.ts:open` is.
    if (file || slashed || kind != fs::file_type::not_found) {
        if (auto refused = closed(env, from, to)) {
            return refused;
        }
    }
    left.look_beside(*from);
    if (to) {
        left.look_beside(*to);
    }
    if (!file && !directory) {
        if (asked.apply && to && *to != *from) {
            if (auto ended = end_stopped_call(env, *from, *to)) {
                return ended;
            }
        }
        if (auto refused = left.refusal_of(*from)) {
            return refused;
        }
        if (!slashed && kind == fs::file_type::not_found) {
            return std::nullopt; // a symbol's name, as `src/a.ts:open` is
        }
        const bool there = kind != fs::file_type::not_found;
        auto f = move_refused("\"" + asked.from + "\" is " +
                                  (there ? "not indexed, so what imports it is not known"
                                         : "no file or directory of the workspace"),
                              there ? "settle if it is new; else `git mv` it"
                                    : "write the path from the workspace's root (`map` with mode "
                                      "file_tree lists them)");
        if (there) {
            f.next.push_back({"settle", {}});
        } else {
            f.status = "not_found";
        }
        return f;
    }
    if (const auto called = directory ? other_spelling(snap, env.root, *from) : std::string{};
        !called.empty()) {
        return move_refused("\"" + *from + "\" is called " + called, "write it so");
    }
    if (!to) {
        return not_below(asked.to);
    }
    if (from->empty()) {
        return move_refused("\"" + asked.from + "\" is the workspace itself",
                            "name a path below its root");
    }
    const auto again = env.call.without("apply");
    const auto dir = from->substr(0, from->size() - last_name(*from).size()); // with its slash
    if (!into && !slashed && !dir.empty()) {
        auto f = move_refused("new_name is a path from the workspace's root, and \"" + asked.to +
                                  "\" may be meant beside " + *from,
                              "say which");
        f.next.push_back(again.with("new_name", render::quote(dir + asked.to)));
        f.next.push_back(again.with("new_name", render::quote("./" + asked.to)));
        return f;
    }
    if (*to == *from) {
        return move_refused(*from + " is there already", "name another path");
    }
    if (indexer::is_within(*to, *from)) {
        return move_refused(*to + " is inside of what is to be moved", "name a path outside of it");
    }
    if (file && kind_on_disk(env.root / core::path_from_utf8(*to)) == fs::file_type::directory) {
        auto f =
            move_refused(*to + " is a directory", "end new_name with / to move the file into it");
        f.next.push_back(again.with("new_name", render::quote(*to + "/")));
        return f;
    }
    return move_path(env, asked, *from, *to, left);
}

} // namespace

std::optional<render::Frame> rename_path(const ToolEnv& env, const PathRename& asked) {
    LeftStagings left(env);
    auto f = path_renamed(env, asked, left);
    if (f) {
        left.tell(*f);
    }
    return f;
}

} // namespace ulsp::mcp::detail
