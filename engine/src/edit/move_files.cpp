#include "engine/edit/move_files.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;
using Problem = ReplaceOutcome::Problem;

bool is_there(const fs::path& path) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

/// `Till.ts` and `till.ts` on a disk where those are one name.
bool other_case(const fs::path& from, const fs::path& to) {
    const auto low = [](const fs::path& path) {
        auto text = core::path_to_utf8(path);
        std::ranges::transform(text, text.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        return text;
    };
    std::error_code ec;
    if (from == to || low(from) != low(to) || !fs::equivalent(from, to, ec) || ec) {
        return false;
    }
    // Two links to one file are two entries, and moving one onto the other does nothing.
    int entries = 0;
    for (fs::directory_iterator each(to.parent_path(), ec), end; !ec && each != end;
         each.increment(ec)) {
        entries += low(each->path().filename()) == low(to.filename()) ? 1 : 0;
    }
    return entries == 1;
}

/// The directories made for the new files; gone again, while empty, unless they are kept.
class NewDirectories {
public:
    NewDirectories() = default;

    ~NewDirectories() {
        for (const auto& path : made_ | std::views::reverse) {
            std::error_code ignored; // somebody put something in it
            fs::remove(path, ignored);
        }
    }

    NewDirectories(const NewDirectories&) = delete;
    NewDirectories& operator=(const NewDirectories&) = delete;
    NewDirectories(NewDirectories&&) = delete;
    NewDirectories& operator=(NewDirectories&&) = delete;

    /// Makes what is missing between `root` and the entry `to`.
    void make_for(const fs::path& root, const fs::path& to) {
        fs::path at = root;
        for (const auto& part : to.lexically_relative(root).parent_path()) {
            const auto next = at / part;
            std::error_code ec;
            const auto kind = fs::symlink_status(next, ec).type();
            if (kind == fs::file_type::not_found) {
                ec.clear();
                if (fs::create_directory(next, ec)) {
                    made_.push_back(next);
                }
            } else if (kind != fs::file_type::directory) {
                throw core::IoError("edit::move_files",
                                    core::path_text(next) +
                                        (kind == fs::file_type::symlink
                                             ? " is a symbolic link, which leads elsewhere"
                                             : " is no directory"),
                                    "name a place that is reached by directories alone");
            }
            if (ec) {
                detail::cannot("create", next, ec.value(), detail::space_fix);
            }
            at = next;
        }
    }

    void keep() noexcept { made_.clear(); }

private:
    std::vector<fs::path> made_;
};

/// Removes `path` if it holds `text`. It is taken aside first and read there, so that a save made
/// meanwhile is seen, and goes back. Where the file is that stays; nullopt: it is gone.
std::optional<fs::path> take_away(const fs::path& path, std::string_view text,
                                  const ReplaceFault& fault = {}) {
    try {
        detail::AsideFile aside(path);
        if (aside.take()) {
            return is_there(path) ? std::optional(path) : std::nullopt;
        }
        bool ours = false;
        try {
            if (fault) {
                fault(path);
            }
            ours = workspace::read_text_if_exists(aside.path()) == text;
        } catch (const core::Error&) { // it goes back, whatever it is
            ours = false;
        }
        if (ours && aside.remove()) {
            return std::nullopt;
        }
        return aside.put_back() ? path : aside.path();
    } catch (const core::Error&) { // nothing can be made beside it: it stays where it is
        return is_there(path) ? std::optional(path) : std::nullopt;
    }
}

class Moving {
public:
    Moving(const fs::path& root, std::span<const FileMove> moves,
           std::span<const Replacement> edits, const ReplaceFault& fault)
        : root_(root), moves_(moves), edits_(edits.begin(), edits.end()), fault_(fault),
          staged_(moves.size()), cased_(moves.size()), placed_(moves.size()) {}

    MoveOutcome run(std::span<const fs::path> emptied) {
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            attempt(i, [&] { stage(i); });
        }
        for (std::size_t i = 0; i < moves_.size() && out_.blocked.empty(); ++i) {
            attempt(i, [&] { place(i); });
        }
        if (!out_.blocked.empty()) {
            take_back();
            return std::move(out_);
        }
        auto written = replace_files(edits_, fault_);
        for (auto& problem : written.blocked) {
            problem.file += moves_.size();
            out_.blocked.push_back(std::move(problem));
        }
        if (!out_.blocked.empty()) {
            take_back();
            return std::move(out_);
        }
        directories_.keep();
        out_.moved = true;
        out_.written = written.written;
        if (auto& failed = written.failed) {
            failed->file += moves_.size();
            out_.failed = std::move(failed);
            return std::move(out_);
        }
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            const auto& move = moves_[i];
            if (cased_[i]) {
                if (core::move_file(move.from, move.to)) {
                    out_.left.push_back(move.from);
                }
            } else if (auto stays = take_away(move.from, move.before, fault_)) {
                out_.left.push_back(std::move(*stays));
            }
        }
        for (const auto& path : emptied) {
            std::error_code ignored; // it is not empty: what is in it is not ours
            fs::remove(path, ignored);
        }
        return std::move(out_);
    }

private:
    template <class Step>
    void attempt(std::size_t i, const Step& step) {
        try {
            step();
        } catch (const core::Error& e) {
            out_.blocked.push_back({i, e.problem(), e.fix()});
        }
    }

    void stage(std::size_t i) {
        const auto& move = moves_[i];
        std::error_code ec;
        if (!core::stays_beneath(root_, move.from.lexically_relative(root_)) ||
            fs::symlink_status(move.from, ec).type() != fs::file_type::regular) {
            throw core::IoError("edit::move_files",
                                core::path_text(move.from) +
                                    " is no regular file, or is reached through a link",
                                "move the file itself, by the path it has");
        }
        if (workspace::read_text_if_exists(move.from) != move.before) {
            out_.blocked.push_back(
                {i, core::path_text(move.from) + " changed on disk since it was read",
                 "make the same call again", true});
            return;
        }
        if (other_case(move.from, move.to)) {
            cased_[i] = true; // one entry, which is renamed at the end
            if (move.before != move.text()) {
                edits_.push_back({move.from, move.before, move.text()});
            }
            return;
        }
        if (is_there(move.to)) {
            if (is_taken(move)) {
                taken(i);
            }
            return; // an earlier call was stopped behind this one
        }
        directories_.make_for(root_, move.to);
        staged_[i] =
            std::make_unique<detail::StagedFile>(move.to, move.text(), fs::canonical(move.from));
    }

    void taken(std::size_t i) {
        out_.blocked.push_back(
            {i, core::path_text(moves_[i].to) + " is there already, and nothing is overwritten",
             "name another path, or move what is there away first"});
    }

    void place(std::size_t i) {
        if (!staged_[i]) {
            return;
        }
        if (fault_) {
            fault_(moves_[i].to);
        }
        if (!staged_[i]->place()) {
            taken(i);
            return;
        }
        placed_[i] = true;
        staged_[i].reset();
    }

    /// The new files go, but for one that somebody wrote to since.
    void take_back() {
        staged_.clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (placed_[i] && take_away(moves_[i].to, moves_[i].text())) {
                directories_.keep();
            }
        }
    }

    const fs::path& root_;
    std::span<const FileMove> moves_;
    std::vector<Replacement> edits_;
    const ReplaceFault& fault_;
    MoveOutcome out_;
    NewDirectories directories_; // gone after what was staged in them
    std::vector<std::unique_ptr<detail::StagedFile>> staged_;
    std::vector<bool> cased_;
    std::vector<bool> placed_;
};

} // namespace

bool is_taken(const FileMove& move) {
    std::error_code ec;
    return is_there(move.to) && !other_case(move.from, move.to) &&
           (fs::symlink_status(move.to, ec).type() != fs::file_type::regular ||
            workspace::read_text_if_exists(move.to) != move.text());
}

MoveOutcome move_files(const fs::path& root, std::span<const FileMove> moves,
                       std::span<const Replacement> edits, std::span<const fs::path> emptied,
                       const ReplaceFault& fault) {
    return Moving(root, moves, edits, fault).run(emptied);
}

} // namespace ulsp::edit
