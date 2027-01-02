#include "edit/stagings.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::edit {

namespace fs = std::filesystem;

bool is_staging(const std::filesystem::path& name) {
    return core::path_to_utf8(name).starts_with(detail::staging_prefix);
}

namespace detail {
namespace {

/// The file that `staging` is of, where it belongs; empty: there is none.
fs::path in_place(const fs::path& staging, const StagingRecord& of) {
    for (const auto& each : entries_of(staging.parent_path())) {
        if (of.names(each)) {
            return each;
        }
    }
    return {};
}

bool is_one_file(const fs::path& one, const fs::path& other) {
    const auto id = file_id(one);
    return id && id == file_id(other);
}

bool is_held_name(const StagingRecord& of, const fs::path& file) {
    const auto name = file.filename();
    return of.names(name) || name == staged_name || name == replaced_name;
}

/// Whether the new file `file` is in its place, by its record `staging`. With something in that it
/// was not yet; but a name can be given by a link, and the other one taken away after that.
bool is_placed(const fs::path& staging, const fs::path& file) {
    const auto held = entries_of(staging);
    return held.empty() || (held.size() == 1 && is_one_file(file, held.front()));
}

/// `all` that is in `staging`, but for a second name of the file that is in its place: the kill
/// came inside of swap_by_link().
std::vector<fs::path> held_alone(const fs::path& staging, const StagingRecord& of,
                                 std::vector<fs::path> all) {
    if (of.what == Staged::written) {
        const auto place = in_place(staging, of);
        std::erase_if(all, [&](const fs::path& file) { return is_one_file(file, place); });
    }
    return all;
}

/// Whether nobody needs what `staging` holds, by what its record says and the disk has. `held` is
/// that, by held_alone().
bool is_done_with(const fs::path& staging, const StagingRecord& of,
                  const std::vector<fs::path>& held) {
    if (held.size() == 1 && held.front().filename() == unfinished_name) {
        return true; // the kill came while it was written: it was nobody's yet
    }
    const auto place = in_place(staging, of);
    const auto there = known_text(place);
    if (held.empty()) {
        return of.what == Staged::written || !there || !of.becomes(*there);
    }
    // An old text is let go only once the new one is seen in its place, or the old one itself. And
    // only for a file that lets in the same: whoever changed that right before the swap changed it
    // of the one that is held here, and has not seen it go.
    const auto is_of_it = [&](std::string_view each) { return of.becomes(each) || of.was(each); };
    const auto is_known = [&](const fs::path& file) {
        if (is_open_for_writing(file)) {
            return false; // before it is read, as where it was taken out
        }
        const auto text = is_held_name(of, file) ? known_text(file) : std::nullopt;
        if (!text) {
            return false; // somebody else's too
        }
        if (of.what == Staged::made) {
            return of.becomes(*text); // that of a plan, and what it was made from is still there
        }
        // A written record can also hold a displaced move original. Matching bytes and access
        // do not account for extra links or metadata the replacement could not carry.
        return there && is_of_it(*text) && is_of_it(*there) && has_access_of(file, place) &&
               replaceable(file);
    };
    // Both texts are there where the kill came inside of swap_by_link().
    const std::size_t most = of.what == Staged::written ? 2 : 1;
    return held.size() <= most && std::ranges::all_of(held, is_known);
}

/// The same as owner_of(); without a record it is nobody who is known to be at work.
Owner maker_of(const fs::path& staging, const std::optional<StagingRecord>& of) {
    return of ? owner_of(staging, *of) : Owner::gone;
}

/// Such a directory below `root`, reached by directories alone.
bool is_staging_below(const fs::path& root, const fs::path& staging) {
    return kind_of(staging) == fs::file_type::directory &&
           core::stays_beneath(root, staging.lexically_relative(root));
}

} // namespace

fs::file_type kind_of(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type();
}

std::vector<fs::path> entries_of(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator each(dir, ec), end; !ec && each != end; each.increment(ec)) {
        out.push_back(each->path());
    }
    return out;
}

std::vector<fs::path> stagings_in(const fs::path& dir) {
    auto out = entries_of(dir);
    std::erase_if(out, [](const fs::path& path) {
        return !is_staging(path.filename()) || kind_of(path) != fs::file_type::directory;
    });
    return out;
}

std::optional<std::string> known_text(const fs::path& file) {
    try {
        return kind_of(file) == fs::file_type::regular ? workspace::read_text_if_exists(file)
                                                       : std::nullopt;
    } catch (const core::Error&) { // it cannot be read, so it is not known
        return std::nullopt;
    }
}

std::vector<fs::path> records_of_new(const fs::path& file, const fs::path& old,
                                     std::string_view before, std::string_view after) {
    auto out = stagings_in(file.parent_path());
    std::erase_if(out, [&](const fs::path& staging) {
        const auto of = record_of(staging);
        return !of || of->what != Staged::made || !of->names(file) || !of->leads(file, old) ||
               !of->was(before) || !of->becomes(after) || owner_of(staging, *of) != Owner::gone ||
               !is_placed(staging, file);
    });
    return out;
}

std::optional<bool> is_as_it_was_put(const fs::path& file, const fs::path& old) {
    std::optional<bool> out;
    for (const auto& staging : stagings_in(file.parent_path())) {
        const auto of = record_of(staging);
        if (of && of->what == Staged::made && of->names(file) && of->leads(file, old) &&
            owner_of(staging, *of) == Owner::gone && is_placed(staging, file)) {
            const auto text = known_text(file);
            out = out.value_or(false) || (text && of->becomes(*text));
        }
    }
    return out;
}

bool clear_staging(const fs::path& staging) {
    const auto of = record_of(staging);
    if (!of || of->what == Staged::old || owner_of(staging, *of) != Owner::gone) {
        return false;
    }
    const auto all = entries_of(staging);
    const auto held = held_alone(staging, *of, all);
    std::error_code ignored; // it stays, as it did
    if (of->what == Staged::made && held.size() == 1 &&
        is_one_file(in_place(staging, *of), held.front())) {
        fs::remove(held.front(), ignored); // the kill came between its two names, as in move_new
        return false;                      // and with nothing in it, it is the record of the file
    }
    if (!is_done_with(staging, *of, held)) {
        return false;
    }
    for (const auto& file : all) {
        fs::remove(file, ignored);
    }
    return fs::remove(staging, ignored);
}

std::optional<fs::path> taken_out(const fs::path& staging, const StagingRecord& of) {
    const auto held = entries_of(staging);
    const auto file =
        std::ranges::find_if(held, [&](const fs::path& each) { return of.names(each); });
    if (file == held.end()) {
        return std::nullopt;
    }
    if (of.what == Staged::old) {
        return held.size() == 1 ? std::optional(*file) : std::nullopt;
    }
    const bool between =
        of.what == Staged::written && held.size() == 2 &&
        kind_of(staging / staged_name) == fs::file_type::regular &&
        kind_of(staging.parent_path() / file->filename()) == fs::file_type::not_found;
    return between ? std::optional(*file) : std::nullopt;
}

void clear_staged(const fs::path& root, const std::set<fs::path>& dirs) {
    for (const auto& dir : dirs) {
        if (!core::stays_beneath(root, (dir / "x").lexically_relative(root))) {
            continue;
        }
        for (const auto& staging : stagings_in(dir)) {
            clear_staging(staging);
        }
    }
}

} // namespace detail

std::vector<fs::path> left_by_stopped(const fs::path& root, std::span<const fs::path> stagings) {
    std::vector<fs::path> out;
    for (const auto& staging : stagings) {
        const auto of = detail::record_of(staging);
        const auto owner = detail::maker_of(staging, of);
        if (owner == detail::Owner::at_work || !detail::is_staging_below(root, staging)) {
            continue;
        }
        auto held = detail::entries_of(staging);
        if (of) {
            held = detail::held_alone(staging, *of, std::move(held));
        }
        if (held.empty()) {
            continue; // the record of a new file, or nothing at all
        }
        const bool known = of && of->what != detail::Staged::old && owner == detail::Owner::gone;
        if (!known || !(detail::is_done_with(staging, *of, held) ||
                        (held.size() == 1 &&
                         detail::is_one_file(detail::in_place(staging, *of), held.front())))) {
            out.push_back(staging);
        }
    }
    return out;
}

std::optional<fs::path> out_of_its_place(const fs::path& staging) {
    const auto of = detail::record_of(staging);
    const auto file = of && detail::owner_of(staging, *of) != detail::Owner::at_work
                          ? detail::taken_out(staging, *of)
                          : std::nullopt;
    return file ? std::optional(staging.parent_path() / file->filename()) : std::nullopt;
}

bool is_made_elsewhere(const fs::path& staging) {
    return detail::maker_of(staging, detail::record_of(staging)) == detail::Owner::unknown;
}

std::vector<fs::path> clear_stopped(const fs::path& root, std::span<const fs::path> stagings) {
    std::vector<fs::path> out;
    for (const auto& staging : stagings) {
        const auto of = detail::record_of(staging);
        const auto owner = detail::maker_of(staging, of);
        if (owner == detail::Owner::at_work || !detail::is_staging_below(root, staging) ||
            detail::clear_staging(staging)) {
            continue;
        }
        // A receipt is another call's to take (finish_move), and nothing is in it to look at.
        const bool receipt = of && of->what == detail::Staged::old;
        if (!(receipt || owner == detail::Owner::unknown) || !detail::entries_of(staging).empty()) {
            out.push_back(staging);
        }
    }
    return out;
}

} // namespace ulsp::edit
