// What a call that was killed had out of its place, and the call after it takes up: an old file
// that was to go for the new one, or a new one that was taken back for the old one; and any that
// was to be written on a disk that has no swap. The record of its directory (staging_record.hpp)
// has both texts, so neither the plan nor the process is needed.
#include "edit/move_entries.hpp"
#include "edit/stagings.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/find_directories.hpp"
#include "workspace/read_text.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <system_error>
#include <vector>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;
using namespace detail;

/// The directory `dir`, if it is one, and all in it.
std::vector<fs::path> directories_of(const fs::path& dir) {
    std::vector<fs::path> out;
    if (kind_of(dir) != fs::file_type::directory) {
        return out;
    }
    out.push_back(dir);
    std::error_code ec;
    for (fs::recursive_directory_iterator each(dir, ec), end; !ec && each != end;
         each.increment(ec)) {
        if (kind_of(each->path()) != fs::file_type::directory) {
            continue;
        }
        if (is_staging(each->path().filename())) {
            each.disable_recursion_pending();
        } else {
            out.push_back(each->path());
        }
    }
    return out;
}

/// Whether `path` is `dir` or in it.
bool is_below(const fs::path& path, const fs::path& dir) {
    const auto rest = below(path, dir);
    return !rest.empty() && *rest.begin() != "..";
}

/// Ends what `staging` has out of its place: a file of `was` that goes once the one of `is` is
/// there, each the path itself or a directory with it. `finished` counts those that are gone,
/// `back` gets those that are in their places again.
void end_one(const fs::path& root, const fs::path& staging, const fs::path& was, const fs::path& is,
             std::size_t& finished, std::vector<fs::path>& back) {
    const auto of = record_of(staging);
    if (!of || of->what != Staged::old || owner_of(staging, *of) != Owner::gone) {
        return;
    }
    const auto held = entries_of(staging);
    std::error_code ignored; // it stays, and is told
    if (held.empty()) {      // it was not out of its place yet, or was gone already
        const bool asked = of->names(was) && of->leads(was, is);
        const auto now = asked && !is_there(was) ? known_text(is) : std::nullopt;
        if (now && of->becomes(*now)) {
            ++finished;
        }
        // Else it is the receipt of another call, which would find nothing without it: till the
        // file is there again. In a directory that goes itself it would only be in the way.
        if (asked || (of->names(was) && is_there(was)) || is_below(staging, was)) {
            fs::remove(staging, ignored);
        }
        return;
    }
    const auto& file = held.front();
    if (held.size() != 1 || !of->names(file) || kind_of(file) != fs::file_type::regular) {
        return;
    }
    const auto old = staging.parent_path() / file.filename();
    if (!is_below(old, was)) {
        return;
    }
    const auto rest = below(old, was);   // `.` where it is the file itself
    if (is_same_file(root, old, file)) { // it was put back by a second name, as in move_new
        fs::remove(file, ignored);
        fs::remove(staging, ignored);
        return;
    }
    const auto kept = rest == "." ? is : is / rest;
    // Else it was to go for another file than the one that is asked for now. This one may have the
    // text by chance, or be a copy or one more name: no call of ours has put it there. So may the
    // one that has come to the new place since. And whoever changed whom one of the two lets in has
    // seen neither go.
    const bool leads = of->leads(old, kept);
    bool proven = leads && is_same_file(root, kept, file);
    if (leads && !proven) {
        const auto which = held_at(kept);            // before it is read
        const bool busy = is_open_for_writing(file); // before it is read as well
        const auto text = workspace::read_text_if_exists(file);
        const auto other = another_file(root, kept, file);
        proven = !busy && text && other && of->was(*text) && of->becomes(*other) &&
                 of->is_for(which) && has_access_of(file, kept);
        if (proven) {
            for (const auto& record : records_of_new(kept, old, *text, *other)) {
                fs::remove(record, ignored);
            }
        }
    }
    if (proven && fs::remove(file, ignored)) {
        ++finished;
    } else if (!is_there(old) && !move_new(root, file, old)) {
        back.push_back(old);
    }
    fs::remove(staging, ignored);
}

} // namespace

Resumed finish_move(const fs::path& root, const fs::path& from, const fs::path& to) {
    Resumed out;
    std::size_t undone = 0; // a new file that was taken back: the move is still to be made
    const auto end_in = [&](const fs::path& dir, const fs::path& was, const fs::path& is,
                            std::size_t& finished) {
        if (core::stays_beneath(root, below(dir / "x", root))) {
            for (const auto& staging : stagings_in(dir)) {
                end_one(root, staging, was, is, finished, out.back);
            }
        }
    };
    const auto directories = directories_of(from);
    if (directories.empty()) {
        end_in(from.parent_path(), from, to, out.finished);
        end_in(to.parent_path(), to, from, undone);
    }
    for (const auto& dir : directories) {
        end_in(dir, from, to, out.finished);
        end_in(dir == from ? to : to / below(dir, from), to, from, undone);
    }
    return out;
}

StoppedWrites put_back_stopped(const fs::path& root, const std::function<bool()>& expired) {
    StoppedWrites out;
    const auto is_one = [](std::string_view name) { return name.starts_with(staging_prefix); };
    for (const auto& each : workspace::find_directories(root, is_one, expired)) {
        const auto staging = root / core::path_from_utf8(each);
        const auto of = record_of(staging);
        const auto owner = of ? owner_of(staging, *of) : Owner::unknown;
        if (!of || of->what != Staged::written || owner == Owner::at_work) {
            continue;
        }
        if (const auto file = taken_out(staging, *of)) {
            const auto place = staging.parent_path() / file->filename();
            if (owner == Owner::gone && !move_new(root, *file, place)) {
                out.back.push_back(place);
            } else if (!is_there(place)) {
                out.stuck.push_back(staging);
            }
        }
        clear_staging(staging); // now, while the file in its place says what in it is of no use
    }
    return out;
}

} // namespace ulsp::edit
