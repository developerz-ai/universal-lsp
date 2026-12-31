#include "edit/move_entries.hpp"

#include "edit/stagings.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::edit {
namespace detail {
namespace {

fs::path below(const fs::path& path, const fs::path& root) {
    return path.lexically_relative(root);
}

/// Whether `dir` has an entry that is written `name`, whatever else the disk takes for it.
bool lists(const fs::path& dir, const fs::path& name) {
    std::error_code ec;
    for (fs::directory_iterator each(dir, ec), end; !ec && each != end; each.increment(ec)) {
        if (each->path().filename() == name) {
            return true;
        }
    }
    return false;
}

/// The directories around `path` say it leads below `root`, and it is a file there.
bool is_file_of(const fs::path& root, const fs::path& path) {
    return core::stays_beneath(root, below(path, root)) && kind_of(path) == fs::file_type::regular;
}

/// Whether `path` is one more name of the file `old`. With that one out of its place it is no other
/// way to the one entry, by a mount, a link on the way or another spelling: it would lead nowhere.
bool is_same_file(const fs::path& root, const fs::path& path, const fs::path& old) {
    const auto id = file_id(path);
    return is_file_of(root, path) && id && id == file_id(old);
}

/// The text of `path`, a file and not `old`, which is out of its place.
std::optional<std::string> another_file(const fs::path& root, const fs::path& path,
                                        const fs::path& old) {
    return is_file_of(root, path) && !is_same_file(root, path, old)
               ? workspace::read_text_beneath(root, below(path, root))
               : std::nullopt;
}

/// Why `old`, out of its place in `aside`, may not go; empty: `kept` is proven.
std::string unproven(const fs::path& root, const fs::path& aside, const FileText& old,
                     const FileText& kept) {
    if (is_same_file(root, kept.path, aside)) {
        return {}; // whatever was written to it by either name
    }
    const auto text = workspace::read_text_if_exists(aside);
    if (!text || (old.text && *text != *old.text)) {
        return "it was saved since";
    }
    const auto other = another_file(root, kept.path, aside);
    if (!other || *other != kept.text.value_or(*text)) {
        return core::path_beneath(root, kept.path) +
               " is not another file with the text that was to go there";
    }
    return {};
}

} // namespace

bool is_there(const fs::path& path) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

std::vector<Respelling> respellings(const fs::path& root, const fs::path& from,
                                    const fs::path& to) {
    const auto old_path = below(from, root);
    const auto new_path = below(to, root);
    if (std::distance(old_path.begin(), old_path.end()) !=
        std::distance(new_path.begin(), new_path.end())) {
        return {};
    }
    std::vector<Respelling> out;
    auto at = root;
    for (auto old_name = old_path.begin(), new_name = new_path.begin(); old_name != old_path.end();
         ++old_name, ++new_name) {
        if (*old_name != *new_name) {
            const auto id = file_id(at / *new_name);
            // Two names that are both listed are two links to one file.
            if (!id || id != file_id(at / *old_name) || lists(at, *new_name)) {
                return {};
            }
            out.push_back({at / *old_name, at / *new_name});
        }
        at /= *old_name;
    }
    return out;
}

std::string respell(const Respelling& name) {
    if (const auto refused = core::move_file(name.from, name.to)) {
        return "it cannot be renamed: " + refused.message();
    }
    return lists(name.to.parent_path(), name.to.filename())
               ? std::string{}
               : "the disk keeps the spelling it has: rename it to a third name, and then to this";
}

Target target_of(const fs::path& root, const FileMove& move) {
    const auto blocked = [](std::string problem, std::string fix) {
        return Target{Target::Is::in_the_way, {std::move(problem), std::move(fix)}};
    };
    auto at = root;
    const auto way = below(move.to, root).parent_path();
    for (const auto& part : way) {
        at /= part;
        const auto kind = kind_of(at);
        if (kind == fs::file_type::not_found) {
            return {};
        }
        if (kind != fs::file_type::directory) {
            return blocked(core::path_beneath(root, at) +
                               (kind == fs::file_type::regular
                                    ? " is no directory"
                                    : " is a symbolic link, which leads elsewhere"),
                           "name a place that is reached by directories alone");
        }
    }
    const auto id = file_id(move.to);
    if (!id) {
        return {};
    }
    const auto name = core::path_beneath(root, move.to);
    if (id == file_id(move.from)) {
        if (!respellings(root, move.from, move.to).empty()) {
            return {Target::Is::respelled, {}};
        }
        // Without a second name it is there twice by a mount.
        return has_other_name(move.to) && !move.changes()
                   ? Target{Target::Is::done, {}}
                   : blocked(name + " and " + core::path_beneath(root, move.from) +
                                 " are one file, by two names",
                             "remove one of them, and move the other if it is not where it is to "
                             "be");
    }
    if (kind_of(move.to) == fs::file_type::regular) {
        const auto there = workspace::read_text_beneath(root, below(move.to, root));
        if (there &&
            there == (move.text() ? move.text() : workspace::read_text_if_exists(move.from))) {
            return {Target::Is::done, {}};
        }
    }
    return blocked(name + " is there already, and nothing is overwritten",
                   "name another path, or move what is there away first");
}

std::optional<MoveOutcome::Left> take_away(const fs::path& root, const FileText& old,
                                           const FileText& kept, bool& wait,
                                           const ReplaceFault& fault) {
    using Left = MoveOutcome::Left;
    try {
        AsideFile aside(old.path, aside_tag(old.text.value_or(""), kept.text.value_or("")));
        if (const auto refused = aside.take(wait)) {
            if (!is_there(old.path)) {
                return std::nullopt;
            }
            wait = false;
            auto why = "it cannot be moved: " + refused.message();
            if (is_same_file(root, kept.path, old.path)) {
                why +=
                    "; till it can, the two names are one file, and nothing written to it is lost";
            }
            return Left{old.path, std::move(why)};
        }
        std::string why;
        try {
            if (fault) {
                fault(old.path);
            }
            why = unproven(root, aside.path(), old, kept);
        } catch (const core::Error& e) {
            why = e.problem();
        }
        if (why.empty() && aside.remove()) {
            return std::nullopt;
        }
        why = why.empty() ? "it cannot be removed" : why;
        return aside.put_back() ? Left{old.path, why}
                                : Left{aside.path(), why + ", and another file is in its place"};
    } catch (const core::Error& e) { // nothing can be made beside it
        return is_there(old.path) ? std::optional(Left{old.path, e.problem()}) : std::nullopt;
    }
}

// ---- directories

MovedDirectories::~MovedDirectories() {
    if (kept_) {
        return;
    }
    for (const auto& path : made_ | std::views::reverse) {
        std::error_code ignored; // somebody put something in it
        fs::remove(path, ignored);
    }
}

void MovedDirectories::add(const fs::path& path) {
    const auto kind = kind_of(path);
    std::error_code ec;
    if (kind == fs::file_type::not_found) {
        if (fs::create_directory(path, ec)) {
            made_.push_back(path);
        }
    } else if (kind != fs::file_type::directory) {
        throw core::IoError("edit::move_files",
                            core::path_beneath(root_, path) + " is no directory, or a link to one",
                            "name a place that is reached by directories alone");
    }
    if (ec) {
        cannot("create", path, ec.value(), space_fix);
    }
}

void MovedDirectories::make_for(const fs::path& to) {
    auto at = root_;
    const auto way = below(to, root_).parent_path();
    for (const auto& part : way) {
        at /= part;
        add(at);
    }
}

void MovedDirectories::make() {
    for (const auto& move : moves_ | std::views::reverse) {
        make_for(move.to);
        const auto before = made_.size();
        add(move.to);
#if !defined(_WIN32) // where a new directory has the list of the one it is in
        if (made_.size() != before) {
            std::error_code ec;
            const auto mode = fs::status(move.from, ec).permissions();
            if (!ec) {
                fs::permissions(move.to, mode | fs::perms::owner_all, ec);
            }
            if (ec) {
                cannot("set the mode of", move.to, ec.value(), space_fix);
            }
            modes_.push_back({move.to, mode});
        }
#else
        static_cast<void>(before);
#endif
    }
}

void MovedDirectories::keep(std::vector<MoveOutcome::Left>& left) {
    kept_ = true;
    for (const auto& [path, mode] : modes_ | std::views::reverse) {
        std::error_code ec;
        fs::permissions(path, mode, ec);
        if (ec) {
            left.push_back({path, "its mode could not be set: " + ec.message()});
        }
    }
}

void MovedDirectories::leave(std::vector<MoveOutcome::Left>& left) const {
    for (const auto& move : moves_) {
        const auto id = file_id(move.from);
        if (kind_of(move.from) != fs::file_type::directory || (id && id == file_id(move.to))) {
            continue; // gone, or the new one itself by another spelling
        }
        std::error_code ec;
        if (fs::remove(move.from, ec)) {
            continue;
        }
        auto held = entries_of(move.from);
        if (held.empty()) {
            left.push_back({move.from, "it is empty, and cannot be removed: " + ec.message()});
            continue;
        }
        std::erase_if(held, [&](const fs::path& entry) {
            return std::ranges::any_of(left, [&](const MoveOutcome::Left& each) {
                const auto rest = each.path.lexically_relative(entry);
                return !rest.empty() && *rest.begin() != "..";
            });
        });
        if (!held.empty()) {
            left.push_back({move.from, "it holds " + core::path_to_utf8(held.front().filename())});
        }
    }
}

} // namespace detail

Resumed finish_move(const std::filesystem::path& root, const std::filesystem::path& from,
                    const std::filesystem::path& to) {
    using namespace detail;
    Resumed out;
    const bool directory = kind_of(from) == fs::file_type::directory;
    if (!core::stays_beneath(root, below(from, root))) {
        return out;
    }
    std::vector<fs::path> stagings;
    const auto look = [&](const fs::path& dir) {
        std::ranges::move(stagings_in(dir), std::back_inserter(stagings));
    };
    look(directory ? from : from.parent_path());
    if (directory) {
        std::error_code ec;
        for (fs::recursive_directory_iterator each(from, ec), end; !ec && each != end;
             each.increment(ec)) {
            if (is_staging(each->path().filename())) {
                each.disable_recursion_pending();
            } else if (kind_of(each->path()) == fs::file_type::directory) {
                look(each->path());
            }
        }
    }
    for (const auto& staging : stagings) {
        const auto tag = aside_tag_in(staging);
        if (tag.empty()) {
            continue;
        }
        for (const auto& file : entries_of(staging)) {
            const auto old = staging.parent_path() / file.filename();
            if (kind_of(file) != fs::file_type::regular || (!directory && old != from)) {
                continue;
            }
            const auto now = directory ? to / below(old, from) : to;
            const auto proven = [&] {
                const auto text = workspace::read_text_if_exists(file);
                const auto kept = another_file(root, now, file);
                return text && kept && tag.starts_with(aside_tag(*text, *kept));
            };
            std::error_code ec;
            if ((is_same_file(root, now, file) || proven()) && fs::remove(file, ec)) {
                ++out.finished;
            } else if (!is_there(old) && !move_new(file, old)) {
                out.back.push_back(old);
            }
        }
        std::error_code ignored; // something is in it still
        fs::remove(staging, ignored);
    }
    return out;
}

} // namespace ulsp::edit
