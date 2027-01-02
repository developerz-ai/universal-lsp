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

#include <algorithm>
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
             std::size_t& finished, Resumed& out, bool undo) {
    const auto of = record_of(staging);
    if (!of || of->what != Staged::old || owner_of(staging, *of) != Owner::gone) {
        return;
    }
    std::error_code listing;
    const bool empty = fs::is_empty(staging, listing);
    const auto held = entries_of(staging);
    const auto remove = [](const fs::path& path) {
        std::error_code error;
        fs::remove(path, error);
        return !is_there(path);
    };
    if (held.empty()) { // it was not out of its place yet, or was gone already
        auto old = was;
        auto kept = is;
        if (is_below(staging, was)) {
            const auto source_dir = staging.parent_path();
            const auto target_dir = (is / below(source_dir, was)).lexically_normal();
            for (const auto& dir : {source_dir, target_dir}) {
                for (const auto& entry : entries_of(dir)) {
                    const auto source = source_dir / entry.filename();
                    const auto target = (target_dir / entry.filename()).lexically_normal();
                    if (of->names(source) && of->leads(source, target)) {
                        old = source;
                        kept = target;
                        break;
                    }
                }
            }
        }
        if (!of->names(old)) {
            return;
        }
        if (!of->leads(old, kept)) {
            if (empty && !listing && is_there(old)) {
                static_cast<void>(remove(staging)); // stale receipt, unrelated to this request
            }
            return;
        }
        if (!empty || listing) {
            out.pending.push_back(staging);
            return;
        }
        const auto now = known_text(kept);
        const bool complete = !is_there(old) && now && (of->becomes(*now) || of->becomes("")) &&
                              of->is_for(held_at(kept));
        if (complete) {
            for (const auto& record : stagings_in(kept.parent_path())) {
                const auto made = record_of(record);
                if (made && made->what == Staged::made && made->names(kept) &&
                    made->leads(kept, old) && made->before == of->before && made->becomes(*now) &&
                    (owner_of(record, *made) != Owner::gone || !remove(record))) {
                    out.pending.push_back(record);
                    return;
                }
            }
        }
        if ((!complete && !is_there(old)) || !remove(staging)) {
            out.pending.push_back(staging);
        } else if (complete) {
            ++finished;
        }
        return;
    }
    const auto names = [&](const fs::path& entry) { return of->names(entry); };
    const auto named = std::ranges::find_if(held, names);
    if (named == held.end()) {
        return;
    }
    const auto& file = *named;
    const auto old = staging.parent_path() / file.filename();
    if (!is_below(old, was)) {
        return;
    }
    const auto rest = below(old, was); // `.` where it is the file itself
    const auto kept = rest == "." ? is : is / rest;
    const bool leads = of->leads(old, kept);
    if (held.size() != 1 || kind_of(file) != fs::file_type::regular) {
        if (leads) {
            out.pending.push_back(staging);
        }
        return;
    }
    if (is_same_file(root, old, file)) { // it was put back by a second name, as in move_new
        if ((!remove(file) || !remove(staging)) && leads) {
            out.pending.push_back(staging);
        }
        return;
    }
    // Else it was to go for another file than the one that is asked for now. This one may have the
    // text by chance, or be a copy or one more name: no call of ours has put it there. So may the
    // one that has come to the new place since. And whoever changed whom one of the two lets in has
    // seen neither go.
    bool proven = leads && is_same_file(root, kept, file);
    std::vector<fs::path> records;
    if (leads && !proven) {
        const auto which = held_at(kept);            // before it is read
        const bool busy = is_open_for_writing(file); // before it is read as well
        const auto text = known_text(file);
        const auto other = known_text(kept);
        const bool known = file_id(file) && file_id(kept) && of->is_for(which);
        proven = !busy && known && text && other && core::stays_beneath(root, below(kept, root)) &&
                 of->was(*text) && of->becomes(*other) && replaceable(file) && replaceable(kept) &&
                 has_access_of(file, kept) && which == held_at(kept);
        if (proven) {
            records = records_of_new(kept, old, *text, *other);
            proven = undo || !records.empty();
        }
    }
    if (proven) {
        if (!remove(file)) {
            out.pending.push_back(file);
            return;
        }
        for (const auto& record : records) {
            if (!remove(record)) {
                out.pending.push_back(record);
                return;
            }
        }
        if (remove(staging)) {
            ++finished;
        } else {
            out.pending.push_back(staging);
        }
    } else if (!is_there(old) && !move_new(root, file, old)) {
        out.back.push_back(old);
        if (!remove(staging) && leads) {
            out.pending.push_back(staging);
        }
    } else if (leads) {
        out.pending.push_back(file);
    }
}

// The kill may come after the old receipt goes but before the new receipt does. Only the
// requested move supplies the reverse path that proves this empty receipt is no longer needed.
void end_receipts(const fs::path& root, const fs::path& dir, const fs::path& was,
                  const fs::path& is, Resumed& out) {
    if (!core::stays_beneath(root, below(dir / "x", root))) {
        return;
    }
    for (const auto& staging : stagings_in(dir)) {
        const auto of = record_of(staging);
        std::error_code error;
        if (!of || of->what != Staged::made || owner_of(staging, *of) != Owner::gone ||
            !fs::is_empty(staging, error) || error) {
            continue;
        }
        const auto& record = *of;
        for (const auto& kept : entries_of(dir)) {
            const auto rest = below(kept, is);
            const auto old = rest == "." ? was : (was / rest).lexically_normal();
            if (!is_below(kept, is) || !record.names(kept) || !record.leads(kept, old) ||
                !core::stays_beneath(root, below(old, root)) ||
                kind_of(old) != fs::file_type::not_found) {
                continue;
            }
            const auto now = known_text(kept);
            if (now && record.becomes(*now)) {
                if (!fs::remove(staging, error) || error) {
                    out.pending.push_back(staging);
                }
                break;
            }
        }
    }
}

} // namespace

Resumed finish_move(const fs::path& root, const fs::path& from, const fs::path& to) {
    Resumed out;
    std::size_t undone = 0; // a new file that was taken back: the move is still to be made
    const auto end_in = [&](const fs::path& dir, const fs::path& was, const fs::path& is,
                            std::size_t& finished, bool undo = false) {
        if (core::stays_beneath(root, below(dir / "x", root))) {
            for (const auto& staging : stagings_in(dir)) {
                end_one(root, staging, was, is, finished, out, undo);
            }
        }
    };
    const auto old_dirs = directories_of(from);
    const auto new_dirs = directories_of(to);
    if (old_dirs.empty() && new_dirs.empty()) {
        end_in(from.parent_path(), from, to, out.finished);
        end_in(to.parent_path(), to, from, undone, true);
    }
    for (const auto& dir : old_dirs) {
        end_in(dir, from, to, out.finished);
    }
    for (const auto& dir : new_dirs) {
        end_in(dir, to, from, undone, true);
    }
    if (out.pending.empty()) {
        if (old_dirs.empty() && new_dirs.empty()) {
            end_receipts(root, to.parent_path(), from, to, out);
        }
        for (const auto& dir : new_dirs) {
            end_receipts(root, dir, from, to, out);
        }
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
                clear_staging(staging); // of the text that was to come instead
            } else if (!is_there(place)) {
                out.stuck.push_back(staging);
            }
        }
    }
    return out;
}

} // namespace ulsp::edit
