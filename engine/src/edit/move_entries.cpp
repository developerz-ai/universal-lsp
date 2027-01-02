#include "edit/move_entries.hpp"

#include "edit/stagings.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/closed_places.hpp"
#include "index/name_syntax.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {
namespace {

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

/// Why `old`, out of its place in `aside`, may not go; empty: `kept` is proven.
std::string unproven(const fs::path& root, const fs::path& aside, const FileText& old,
                     const FileText& kept) {
    if (is_same_file(root, kept.path, aside)) {
        return {}; // whatever was written to it by either name
    }
    if (is_open_for_writing(aside)) { // before it is read: then nobody writes to it after that
        return "a program has it open and may still write to it";
    }
    const auto text = workspace::read_text_if_exists(aside);
    if (!text || (old.text && *text != *old.text)) {
        return "it was saved since";
    }
    if (old.only && held_at(aside) != old.only) {
        return "it is another file by now, with the same text";
    }
    const auto name = core::path_beneath(root, kept.path);
    const auto which = held_at(kept.path); // before it is read
    if (!old.only || !kept.only || !file_id(aside) || !file_id(kept.path)) {
        return "the identities of the two files could not be verified";
    }
    const auto other = another_file(root, kept.path, aside);
    if (!other || *other != kept.text.value_or(*text)) {
        return name + " is not another file with the text that was to go there";
    }
    if (which != kept.only || which != held_at(kept.path)) {
        return name +
               " is another file by now than the one that was to go there, with the same text";
    }
    if (!replaceable(aside) || !replaceable(kept.path) || !has_access_of(aside, kept.path)) {
        return "its owner, its mode or its access list is not that of " + name;
    }
    return {};
}

} // namespace

bool is_there(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    return ec != std::errc::no_such_file_or_directory && status.type() != fs::file_type::not_found;
}

fs::path below(const fs::path& path, const fs::path& root) {
    return path.lexically_relative(root);
}

bool is_same_file(const fs::path& root, const fs::path& path, const fs::path& old) {
    const auto id = file_id(path);
    return is_file_of(root, path) && id && id == file_id(old);
}

std::optional<std::string> another_file(const fs::path& root, const fs::path& path,
                                        const fs::path& old) {
    return is_file_of(root, path) && !is_same_file(root, path, old)
               ? workspace::read_text_beneath(root, below(path, root))
               : std::nullopt;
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

namespace {

/// What is at the new place, or on the way there.
Target at_new_place(const fs::path& root, const FileMove& move) {
    const auto blocked = [](std::string problem, std::string fix) {
        return Target{Target::Is::in_the_way, {std::move(problem), std::move(fix)}, {}};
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
    const auto name = core::path_beneath(root, move.to);
    if (!id) {
        return is_there(move.to) ? blocked(name + " is there but its identity cannot be verified",
                                           "check its access or choose another path")
                                 : Target{};
    }
    if (id == file_id(move.from)) {
        if (!respellings(root, move.from, move.to).empty()) {
            return {Target::Is::respelled, {}, {}};
        }
        // A bind alias of a parent is not another directory entry, even when the
        // inode also has genuine hard links elsewhere.
        const bool same_entry = move.to.filename() == move.from.filename() &&
                                file_id(move.to.parent_path()) == file_id(move.from.parent_path());
        return !same_entry && has_other_name(move.to) && !move.changes()
                   ? Target{Target::Is::done, {}, {}}
                   : blocked(name + " and " + core::path_beneath(root, move.from) +
                                 " are one file, by two names",
                             "remove one of them, and move the other if it is not where it is to "
                             "be");
    }
    if (kind_of(move.to) == fs::file_type::regular) {
        const auto there = workspace::read_text_beneath(root, below(move.to, root));
        const auto old = move.before ? move.before : workspace::read_text_if_exists(move.from);
        if (there && old && there == (move.after ? move.after : old)) {
            // The same text is no proof that it is the same file: this one has a mode and names of
            // its own, and so has the old one. Nor is a record, where a call was killed before it
            // had put anything there: but one of ours is open to whom the old one is.
            auto records = records_of_new(move.to, move.from, *old, *there);
            return !records.empty() && file_id(move.from) && replaceable(move.from) &&
                           replaceable(move.to) && has_access_of(move.to, move.from)
                       ? Target{Target::Is::done, {}, std::move(records)}
                       : blocked(name +
                                     " is there already, with the text that was to go there, and "
                                     "nothing is overwritten",
                                 "remove it if it is not needed, settle, then make the same call");
        }
    }
    if (const auto as_put = is_as_it_was_put(move.to, move.from)) {
        const auto old = core::path_beneath(root, move.from);
        return *as_put ? blocked(name + " is there already: a call that was stopped has put it "
                                        "there, and nobody has written to it since",
                                 "remove it, for " + old +
                                     " is still there and is what moves; settle, then make the "
                                     "same call")
                       : blocked(name + " is there already: a call that was stopped has put it "
                                        "there, and it was saved since",
                                 "take over into " + old +
                                     " what is new in it, remove it, "
                                     "settle, then make the same call");
    }
    return blocked(name + " is there already, and nothing is overwritten",
                   "name another path, or move what is there away first");
}

} // namespace

Target target_of(const fs::path& root, const FileMove& move) {
    auto target = at_new_place(root, move);
    if (target.is != Target::Is::in_the_way && move.changes() && !replaceable(move.from)) {
        return {Target::Is::in_the_way,
                {core::path_beneath(root, move.from) +
                     " has links or metadata that cannot be preserved",
                 "move it without changing its bytes or edit it by hand"},
                {}};
    }
    if (target.is == Target::Is::nothing || target.is == Target::Is::done) {
        // Else the move would be made with the old file still there, for everybody to edit.
        if (const auto refused = leave_refused(move.from)) {
            return {Target::Is::in_the_way,
                    {core::path_beneath(root, move.from) +
                         " cannot be taken out of its directory: " + refused.message(),
                     "make the directory writable for this account, then make the same call"},
                    {}};
        }
    }
    return target;
}

void find_gone(const fs::path& root, std::span<const FileMove> moves,
               std::span<const std::optional<FileId>> alone, std::vector<MoveOutcome::Gone>& gone) {
    std::map<FileId, MoveOutcome::Gone*> wanted;
    std::set<fs::path> new_paths;
    for (auto& each : gone) {
        new_paths.insert(moves[each.move].to);
        if (alone[each.move]) {
            wanted.emplace(*alone[each.move], &each);
        }
    }
    constexpr std::size_t most = 200'000; // a second or so
    std::size_t seen = 0;
    std::error_code ec;
    const auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator at(root, options, ec), end;
         !wanted.empty() && !ec && at != end && ++seen <= most; at.increment(ec)) {
        const auto name = at->path().filename();
        if (is_staging(name) || !repository_data(core::path_to_utf8(name)).empty()) {
            at.disable_recursion_pending();
            continue;
        }
        const auto id = file_id(at->path());
        const auto found = id ? wanted.find(*id) : wanted.end();
        if (found != wanted.end() && !new_paths.contains(at->path())) {
            found->second->now = at->path();
            wanted.erase(found);
        }
    }
}

std::string who_names(const fs::path& root, std::span<const FileMove> moves,
                      std::span<const Replacement> edits, const fs::path& file) {
    const auto name = core::path_to_utf8(file.filename());
    const auto stem = std::string_view(name).substr(0, name.find('.', 1));
    const auto has = [&](std::string_view text) { return indexer::has_word(text, stem); };
    for (const auto& move : moves) {
        if ((move.before && has(*move.before)) || (move.after && has(*move.after))) {
            return core::path_beneath(root, move.from);
        }
    }
    for (const auto& edit : edits) {
        if (has(edit.before) || has(edit.after)) {
            return core::path_beneath(root, edit.path);
        }
    }
    return {};
}

namespace {

TakenAway remove_old(const fs::path& root, const FileText& old, const FileText& kept, bool& wait,
                     const ReplaceFault& fault, const std::function<void()>& proven,
                     fs::path& receipt) {
    using Left = MoveOutcome::Left;
    try {
        AsideFile aside(root, old.path,
                        staging_tag(Staged::old, old.text.value_or(""), kept.text.value_or(""),
                                    old.path, kept.path,
                                    kept.only ? kept.only : held_at(kept.path)));
        if (const auto refused = aside.take(wait)) {
            if (!is_there(old.path)) {
                return {{}, true};
            }
            wait = false;
            auto why = "it cannot be moved: " + refused.message();
            if (is_same_file(root, kept.path, old.path)) {
                why +=
                    "; till it can, the two names are one file, and nothing written to it is lost";
            }
            return {Left{old.path, std::move(why)}};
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
        if (why.empty()) {
            if (aside.remove()) {
                receipt = aside.path().parent_path();
                if (proven) {
                    proven();
                }
                return {};
            }
            why = "it cannot be removed";
        }
        if (aside.put_back()) {
            return {Left{old.path, why}};
        }
        return {Left{aside.path(), why + (is_there(old.path) ? ", and another file is in its place"
                                                             : ", nor be put back")}};
    } catch (const core::Error& e) { // nothing can be made beside it
        return is_there(old.path) ? TakenAway{Left{old.path, e.problem()}} : TakenAway{{}, true};
    }
}

} // namespace

TakenAway take_away(const fs::path& root, const FileText& old, const FileText& kept, bool& wait,
                    const ReplaceFault& fault, const std::function<void()>& proven) {
    fs::path receipt;
    auto result = remove_old(root, old, kept, wait, fault, proven, receipt);
    if (!receipt.empty() && is_there(receipt)) {
        result.left = MoveOutcome::Left{receipt, "the cleanup receipt could not be removed"};
    }
    return result;
}

// ---- directories

MovedDirectories::~MovedDirectories() {
    if (kept_) {
        return;
    }
    for (const auto& path : made_ | std::views::reverse) {
        [[maybe_unused]] const auto kept = remove_dir(root_, path); // somebody put something in it
    }
}

void MovedDirectories::add(const fs::path& path, Made whose) {
    if (kind_of(path) == fs::file_type::not_found) {
        const auto refused = make_dir(root_, path, whose);
        if (!refused) {
            made_.push_back(path);
            return;
        }
        if (refused != std::errc::file_exists) {
            cannot("create", path, refused.value(), space_fix);
        }
    }
    if (kind_of(path) != fs::file_type::directory) {
        throw core::IoError("edit::move_files",
                            core::path_beneath(root_, path) + " is no directory, or a link to one",
                            "name a place that is reached by directories alone");
    }
}

void MovedDirectories::make_for(const fs::path& to) {
    auto at = root_;
    const auto way = below(to, root_).parent_path();
    for (const auto& part : way) {
        at /= part;
        add(at, Made::as_any_other);
    }
}

void MovedDirectories::make() {
    for (const auto& move : moves_ | std::views::reverse) {
        make_for(move.to);
        const auto before = made_.size();
        // Who has a directory open lists what comes into it, whatever its rules are by then.
        add(move.to, Made::own);
        if (made_.size() != before) {
            std::error_code ec;
            const auto mode = fs::status(move.from, ec).permissions();
            if (!ec) {
                ec = give_access(root_, move.from, move.to);
            }
            if (ec) {
                cannot("give the owner, the group and the access rules of the old directory to",
                       move.to, ec.value(),
                       "make that directory yourself, for whom it is to be open, then make the "
                       "same call: one that is there is used as it is");
            }
            modes_.push_back({move.to, mode});
        }
    }
}

void MovedDirectories::keep(std::vector<MoveOutcome::Left>& left) {
    kept_ = true;
    for (const auto& [path, mode] : modes_ | std::views::reverse) {
        if (const auto refused = set_mode(root_, path, mode)) {
            left.push_back({path, "its mode could not be set: " + refused.message()});
        }
    }
}

void MovedDirectories::leave(std::vector<MoveOutcome::Left>& left) const {
    for (const auto& move : moves_) {
        const auto id = file_id(move.from);
        if (kind_of(move.from) != fs::file_type::directory || (id && id == file_id(move.to))) {
            continue; // gone, or the new one itself by another spelling
        }
        const auto refused = remove_dir(root_, move.from);
        if (!refused) {
            continue;
        }
        auto held = entries_of(move.from);
        if (held.empty()) {
            left.push_back({move.from, "it is empty, and cannot be removed: " + refused.message()});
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

} // namespace ulsp::edit::detail
