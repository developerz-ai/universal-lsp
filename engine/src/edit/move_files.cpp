#include "engine/edit/move_files.hpp"

#include "edit/move_entries.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;
using detail::Target;

class Moving {
public:
    Moving(const fs::path& root, std::span<const FileMove> moves,
           std::span<const Replacement> edits, std::span<const DirectoryMove> directories,
           const ReplaceFault& fault)
        : root_(root), moves_(moves), edits_(edits.begin(), edits.end()), fault_(fault),
          directories_(root, directories), old_directories_(directories), staged_(moves.size()),
          cased_(moves.size()), placed_(moves.size()) {}

    MoveOutcome run() {
        clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (const auto id = detail::file_id(moves_[i].from)) {
                old_files_.insert(*id);
            }
        }
        attempt(0, [&] { directories_.make(); });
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
            out_.blocked.push_back(of_ours(std::move(problem)));
        }
        if (!out_.blocked.empty()) {
            take_back();
            return std::move(out_);
        }
        directories_.keep(out_.left);
        out_.moved = true;
        out_.written = written.written;
        if (auto& failed = written.failed) {
            out_.failed = of_ours(std::move(*failed));
            for (auto& each : written.left) {
                out_.stuck.push_back(of_ours(std::move(each)));
            }
            return std::move(out_);
        }
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            const auto& move = moves_[i];
            if (cased_[i]) {
                continue;
            }
            if (auto left = detail::take_away(root_, {move.from, move.before},
                                              {move.to, move.text()}, fault_)) {
                out_.left.push_back(std::move(*left));
            }
        }
        respell();
        directories_.leave(out_.left);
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

    /// `problem` of one of `edits_`, as an outcome counts files.
    ReplaceOutcome::Problem of_ours(ReplaceOutcome::Problem problem) const {
        const auto given = edits_.size() - own_.size();
        problem.file =
            problem.file < given ? problem.file + moves_.size() : own_[problem.file - given];
        return problem;
    }

    /// What the same call had staged when it was killed. Only what is written again now: an old
    /// text may be the one copy of a save that came in between.
    void clear() const {
        std::map<fs::path, std::vector<std::string_view>> known;
        for (const auto& each : old_directories_) {
            known[each.from];
        }
        for (const auto& move : moves_) {
            known[move.from.parent_path()];
            known[move.to.parent_path()].push_back(move.text());
        }
        for (const auto& edit : edits_) {
            known[edit.path.parent_path()].push_back(edit.after);
        }
        detail::clear_staged(root_, known);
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
        auto target = detail::target_of(root_, move);
        switch (target.is) {
        case Target::Is::in_the_way:
            out_.blocked.push_back(
                {i, std::move(target.problem.problem), std::move(target.problem.fix)});
            return;
        case Target::Is::respelled:
            cased_[i] = true; // one entry, which is renamed at the end
            if (move.before != move.text()) {
                edits_.push_back({move.from, move.before, move.text()});
                own_.push_back(i);
            }
            return;
        case Target::Is::done:
            // Of two that go one after the other's place, each would take the other for its new
            // one.
            if (const auto id = detail::file_id(move.to); id && old_files_.contains(*id)) {
                out_.blocked.push_back(
                    {i,
                     core::path_text(move.to.lexically_relative(root_)) + " is to be moved itself",
                     "move them one after the other"});
            }
            return;
        case Target::Is::nothing:
            break;
        }
        if (move.before != move.text()) {
            detail::require_writable(move.from);
        }
        directories_.make_for(move.to);
        staged_[i] =
            std::make_unique<detail::StagedFile>(move.to, move.text(), fs::canonical(move.from));
    }

    void place(std::size_t i) {
        if (!staged_[i]) {
            return;
        }
        if (fault_) {
            fault_(moves_[i].to);
        }
        if (!staged_[i]->place()) {
            out_.blocked.push_back(
                {i, core::path_text(moves_[i].to) + " is there already, and nothing is overwritten",
                 "name another path, or move what is there away first"});
            return;
        }
        placed_[i] = true;
        staged_[i].reset();
    }

    /// The new files go, but for one that somebody wrote to since, or whose old one is not there.
    void take_back() {
        staged_.clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            const auto& move = moves_[i];
            if (placed_[i]) {
                static_cast<void>(
                    detail::take_away(root_, {move.to, move.text()}, {move.from, move.before}));
            }
        }
    }

    /// Each name once, a directory's for all that is in it.
    void respell() {
        std::map<fs::path, fs::path> names;
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (cased_[i]) {
                for (auto& name : detail::respellings(root_, moves_[i].from, moves_[i].to)) {
                    names.emplace(std::move(name.from), std::move(name.to));
                }
            }
        }
        for (const auto& [from, to] : names) { // a directory before what is in it
            if (auto why = detail::respell({from, to}); !why.empty()) {
                out_.left.push_back({from, std::move(why)});
            }
        }
    }

    const fs::path& root_;
    std::span<const FileMove> moves_;
    std::vector<Replacement> edits_;
    std::vector<std::size_t> own_; // the last of them are these moves'
    const ReplaceFault& fault_;
    MoveOutcome out_;
    detail::MovedDirectories directories_; // gone after what was staged in them
    std::span<const DirectoryMove> old_directories_;
    std::set<detail::FileId> old_files_;
    std::vector<std::unique_ptr<detail::StagedFile>> staged_;
    std::vector<bool> cased_;
    std::vector<bool> placed_;
};

} // namespace

std::optional<MoveProblem> in_the_way(const std::filesystem::path& root, const FileMove& move) {
    auto target = detail::target_of(root, move);
    return target.is == Target::Is::in_the_way ? std::optional(std::move(target.problem))
                                               : std::nullopt;
}

MoveOutcome move_files(const std::filesystem::path& root, std::span<const FileMove> moves,
                       std::span<const Replacement> edits,
                       std::span<const DirectoryMove> directories, const ReplaceFault& fault) {
    return Moving(root, moves, edits, directories, fault).run();
}

} // namespace ulsp::edit
