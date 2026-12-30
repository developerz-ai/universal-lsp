#include "edit/move_entries.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <iterator>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::edit {

bool is_staging(const std::filesystem::path& name) {
    return core::path_to_utf8(name).starts_with(detail::staging_prefix);
}

namespace detail {
namespace {

fs::file_type kind_of(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type();
}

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

/// The entries of `dir` that `takes`, listed before any of them goes.
template <class Takes>
std::vector<fs::path> entries_of(const fs::path& dir, const Takes& takes) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator each(dir, ec), end; !ec && each != end; each.increment(ec)) {
        if (takes(each->path())) {
            out.push_back(each->path());
        }
    }
    return out;
}

bool is_staging_directory(const fs::path& path) {
    return is_staging(path.filename()) && kind_of(path) == fs::file_type::directory;
}

constexpr std::size_t digits_of_a_text = 16;

/// The two texts of a file that is out of its place, in the name of where it is: the one it had,
/// and that of the new file. So a later call can prove both without the plan of this one.
std::string tag_of(std::string_view old, std::string_view kept) {
    std::string out;
    for (const auto text : {old, kept}) {
        std::array<char, digits_of_a_text> digits{};
        const auto written =
            std::to_chars(digits.data(), digits.data() + digits.size(), core::hash64(text), 16);
        out += std::string(static_cast<std::size_t>(digits.data() + digits.size() - written.ptr),
                           '0') +
               std::string(digits.data(), written.ptr) + "-";
    }
    return out;
}

/// The name of `staging` behind what all have; empty: it is not of a file out of its place.
std::string tag_in(const fs::path& staging) {
    auto name = core::path_to_utf8(staging.filename()).substr(std::string(staging_prefix).size());
    constexpr auto one = digits_of_a_text + 1;
    const bool tagged = name.size() > 2 * one && name[one - 1] == '-' && name[2 * one - 1] == '-';
    return tagged ? name : std::string{};
}

/// The directories around `path` say it leads below `root`, and it is a file there and not `old`,
/// which may be out of its place.
std::optional<std::string> another_file(const fs::path& root, const fs::path& path,
                                        const fs::path& old) {
    const auto id = file_id(path);
    if (!core::stays_beneath(root, below(path, root)) || kind_of(path) != fs::file_type::regular ||
        !id || id == file_id(old)) {
        return std::nullopt;
    }
    return workspace::read_text_beneath(root, below(path, root));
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
            return blocked(core::path_text(below(at, root)) +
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
    const auto name = core::path_text(below(move.to, root));
    if (id == file_id(move.from)) {
        return !respellings(root, move.from, move.to).empty()
                   ? Target{Target::Is::respelled, {}}
                   : blocked(name + " and " + core::path_text(below(move.from, root)) +
                                 " are one file, by two names",
                             "remove one of them, and move the other if it is not where it is to "
                             "be");
    }
    if (kind_of(move.to) == fs::file_type::regular &&
        workspace::read_text_beneath(root, below(move.to, root)) == move.text()) {
        return {Target::Is::done, {}};
    }
    return blocked(name + " is there already, and nothing is overwritten",
                   "name another path, or move what is there away first");
}

std::optional<MoveOutcome::Left> take_away(const fs::path& root, const FileText& old,
                                           const FileText& kept, const ReplaceFault& fault) {
    using Left = MoveOutcome::Left;
    try {
        AsideFile aside(old.path, tag_of(old.text.value_or(""), kept.text.value_or("")));
        if (const auto refused = aside.take()) {
            return is_there(old.path)
                       ? std::optional(Left{old.path, "it cannot be moved: " + refused.message()})
                       : std::nullopt;
        }
        std::string why;
        try {
            if (fault) {
                fault(old.path);
            }
            // With the old one out of its place: a path that leads to it leads nowhere now.
            const auto text = workspace::read_text_if_exists(aside.path());
            const auto other = another_file(root, kept.path, aside.path());
            if (!text || (old.text && *text != *old.text)) {
                why = "it was saved since";
            } else if (!other || (kept.text && *other != *kept.text)) {
                why = core::path_text(kept.path) +
                      " is not another file with the text that was to go there";
            }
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

void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& known) {
    for (const auto& [dir, texts] : known) {
        if (!core::stays_beneath(root, below(dir / "x", root))) {
            continue;
        }
        for (const auto& staging : entries_of(dir, is_staging_directory)) {
            if (!tag_in(staging).empty()) {
                continue;
            }
            const auto held = entries_of(staging, [](const fs::path&) { return true; });
            const bool ours = std::ranges::all_of(held, [&](const fs::path& file) {
                if (kind_of(file) != fs::file_type::regular || file.filename() == replaced_name) {
                    return false; // the second may be all that is left of the file it was
                }
                std::error_code ec;
                const auto size = fs::file_size(file, ec);
                const auto may_be = [&](std::string_view text) {
                    return !ec && size <= text.size();
                };
                if (std::ranges::none_of(texts, may_be)) {
                    return false;
                }
                const auto text = workspace::read_text_if_exists(file);
                return text && std::ranges::any_of(texts, [&](std::string_view each) {
                           return each.starts_with(*text);
                       });
            });
            if (!ours) {
                continue;
            }
            std::error_code ignored; // it stays, as it did
            for (const auto& file : held) {
                fs::remove(file, ignored);
            }
            fs::remove(staging, ignored);
        }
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
                            core::path_text(path) + " is no directory, or a link to one",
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
        if (kind_of(move.from) != fs::file_type::directory ||
            file_id(move.from) == file_id(move.to)) {
            continue; // gone, or the new one itself by another spelling
        }
        std::error_code ec;
        if (fs::remove(move.from, ec)) {
            continue;
        }
        const auto held = entries_of(move.from, [&](const fs::path& entry) {
            return std::ranges::none_of(left, [&](const MoveOutcome::Left& each) {
                const auto rest = each.path.lexically_relative(entry);
                return !rest.empty() && *rest.begin() != "..";
            });
        });
        if (!held.empty()) {
            left.push_back({move.from, "it holds " + core::path_text(held.front().filename())});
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
        std::ranges::copy(entries_of(dir, is_staging_directory), std::back_inserter(stagings));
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
        const auto tag = tag_in(staging);
        if (tag.empty()) {
            continue;
        }
        for (const auto& file : entries_of(staging, [](const fs::path&) { return true; })) {
            const auto old = staging.parent_path() / file.filename();
            if (kind_of(file) != fs::file_type::regular || (!directory && old != from)) {
                continue;
            }
            const auto now = directory ? to / below(old, from) : to;
            const auto text = workspace::read_text_if_exists(file);
            const auto kept = another_file(root, now, file);
            std::error_code ec;
            if (text && kept && tag.starts_with(tag_of(*text, *kept)) && fs::remove(file, ec)) {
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
