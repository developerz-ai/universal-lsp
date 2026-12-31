#include "edit/stagings.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <system_error>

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

/// Whether nobody needs what `staging` holds, by what its record says and the disk has.
bool is_done_with(const fs::path& staging, const StagingRecord& of,
                  const std::vector<fs::path>& held, std::span<const std::string_view> again) {
    const auto there = known_text(in_place(staging, of));
    if (held.empty()) {
        return of.what == Staged::written || !there || !of.becomes(*there);
    }
    const auto text = held.size() == 1 && is_held_name(of, held.front()) ? known_text(held.front())
                                                                         : std::nullopt;
    if (!text) {
        return false; // somebody else's too
    }
    // The old text is let go only once the new one is seen in its place, or the old one itself.
    const bool one_of_two = of.becomes(*text) || (of.what == Staged::written && of.was(*text));
    if (there && (text->empty() || (one_of_two && (of.becomes(*there) || of.was(*there))))) {
        return true;
    }
    const auto begins = [&](std::string_view whole) { // the kill came while it was written
        return whole.starts_with(*text) && of.becomes(whole);
    };
    return (there && begins(*there)) || std::ranges::any_of(again, begins);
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

std::vector<fs::path> records_of_new(const fs::path& file, std::string_view before,
                                     std::string_view after) {
    auto out = stagings_in(file.parent_path());
    std::erase_if(out, [&](const fs::path& staging) {
        const auto of = record_of(staging);
        return !of || of->what != Staged::made || !of->names(file) || !of->was(before) ||
               !of->becomes(after) || at_work(staging, *of) || !is_placed(staging, file);
    });
    return out;
}

std::optional<bool> is_as_it_was_put(const fs::path& file) {
    std::optional<bool> out;
    for (const auto& staging : stagings_in(file.parent_path())) {
        const auto of = record_of(staging);
        if (of && of->what == Staged::made && of->names(file) && !at_work(staging, *of) &&
            is_placed(staging, file)) {
            const auto text = known_text(file);
            out = out.value_or(false) || (text && of->becomes(*text));
        }
    }
    return out;
}

bool clear_staging(const fs::path& staging, std::span<const std::string_view> again) {
    const auto of = record_of(staging);
    if (!of || of->what == Staged::old || at_work(staging, *of)) {
        return false;
    }
    const auto held = entries_of(staging);
    std::error_code ignored; // it stays, as it did
    if (of->what == Staged::made && held.size() == 1 &&
        is_one_file(in_place(staging, *of), held.front())) {
        fs::remove(held.front(), ignored); // the kill came between its two names, as in move_new
        return false;                      // and with nothing in it, it is the record of the file
    }
    if (!is_done_with(staging, *of, held, again)) {
        return false;
    }
    for (const auto& file : held) {
        fs::remove(file, ignored);
    }
    return fs::remove(staging, ignored);
}

void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& written) {
    for (const auto& [dir, texts] : written) {
        if (!core::stays_beneath(root, (dir / "x").lexically_relative(root))) {
            continue;
        }
        for (const auto& staging : stagings_in(dir)) {
            clear_staging(staging, texts);
        }
    }
}

} // namespace detail

std::vector<fs::path> left_by_stopped(const fs::path& root, std::span<const fs::path> stagings) {
    std::vector<fs::path> out;
    for (const auto& staging : stagings) {
        const auto of = detail::record_of(staging);
        if (detail::kind_of(staging) != fs::file_type::directory ||
            !core::stays_beneath(root, staging.lexically_relative(root)) ||
            (of && detail::at_work(staging, *of))) {
            continue;
        }
        const auto held = detail::entries_of(staging);
        if (held.empty()) {
            continue; // the record of a new file, or nothing at all
        }
        const bool known = of && of->what != detail::Staged::old;
        if (!known || !(detail::is_done_with(staging, *of, held, {}) ||
                        detail::is_one_file(detail::in_place(staging, *of), held.front()))) {
            out.push_back(staging);
        }
    }
    return out;
}

std::optional<fs::path> out_of_its_place(const fs::path& staging) {
    const auto of = detail::record_of(staging);
    const auto held = detail::entries_of(staging);
    return of && of->what == detail::Staged::old && held.size() == 1 && of->names(held.front()) &&
                   !detail::at_work(staging, *of)
               ? std::optional(staging.parent_path() / held.front().filename())
               : std::nullopt;
}

std::vector<fs::path> clear_stopped(const fs::path& root, std::span<const fs::path> stagings) {
    std::vector<fs::path> out;
    for (const auto& staging : stagings) {
        const auto of = detail::record_of(staging);
        if (detail::kind_of(staging) == fs::file_type::directory &&
            core::stays_beneath(root, staging.lexically_relative(root)) &&
            !(of && detail::at_work(staging, *of)) && !detail::clear_staging(staging)) {
            out.push_back(staging);
        }
    }
    return out;
}

} // namespace ulsp::edit
