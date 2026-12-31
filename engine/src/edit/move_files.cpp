#include "engine/edit/move_files.hpp"

#include "edit/move_entries.hpp"
#include "edit/stagings.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::edit {
namespace {

namespace fs = std::filesystem;
using detail::Link;
using detail::Target;

/// How the new file comes to its place.
enum class How : std::uint8_t {
    not_yet,
    was_there, // from an earlier call, or somebody's
    respelled, // it is the old one, whose name is written anew at the end
    renamed,   // the same, for it can have no second name
    linked,
    copied, // from the old file, or with another text
};

class Moving {
public:
    Moving(const fs::path& root, std::span<const FileMove> moves,
           std::span<const Replacement> edits, std::span<const DirectoryMove> directories,
           const ReplaceFault& fault)
        : root_(root), moves_(moves), edits_(edits.begin(), edits.end()), fault_(fault),
          directories_(root, directories), old_directories_(directories), staged_(moves.size()),
          how_(moves.size(), How::not_yet) {}

    MoveOutcome run() {
        clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            old_paths_.insert(moves_[i].from);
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
        settle();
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
            if (auto left = finish(i)) {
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
            known[move.to.parent_path()];
            if (move.changes()) {
                known[move.to.parent_path()].push_back(*move.after);
            }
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
                                core::path_beneath(root_, move.from) +
                                    " is no regular file, or is reached through a link",
                                "move the file itself, by the path it has");
        }
        if (move.before && workspace::read_text_if_exists(move.from) != move.before) {
            out_.blocked.push_back(drifted(i));
            return;
        }
        auto target = detail::target_of(root_, move);
        switch (target.is) {
        case Target::Is::in_the_way:
            out_.blocked.push_back(
                {i, std::move(target.problem.problem), std::move(target.problem.fix)});
            return;
        case Target::Is::respelled:
            how_[i] = How::respelled;
            if (move.after && move.changes()) {
                edits_.push_back({move.from, move.before.value_or(""), *move.after});
                own_.push_back(i);
            }
            return;
        case Target::Is::done:
            // Of two that go one after the other's place, each would take the other for its new
            // one.
            if (const auto id = detail::file_id(move.to);
                id && (old_paths_.contains(move.to) ||
                       (old_files_.contains(*id) && id != detail::file_id(move.from)))) {
                out_.blocked.push_back(
                    {i, core::path_beneath(root_, move.to) + " is to be moved itself",
                     "move them one after the other"});
            }
            how_[i] = How::was_there;
            return;
        case Target::Is::nothing:
            break;
        }
        directories_.make_for(move.to);
        if (move.changes()) {
            detail::require_writable(move.from);
            staged_[i] = copy_of(move);
        }
    }

    /// The new file as one of its own, staged beside its place.
    static std::unique_ptr<detail::StagedFile> copy_of(const FileMove& move) {
        const auto original = fs::canonical(move.from);
        const std::optional<std::string>& planned = move.text();
        const auto text =
            planned ? *planned : workspace::read_text_if_exists(original).value_or("");
        return std::make_unique<detail::StagedFile>(move.to, text, original,
                                                    detail::written_tag(text, text));
    }

    ReplaceOutcome::Problem drifted(std::size_t i) const {
        return {i, core::path_beneath(root_, moves_[i].from) + " changed on disk since it was read",
                "make the same call again", true};
    }

    void place(std::size_t i) {
        const auto& move = moves_[i];
        if (how_[i] != How::not_yet) {
            return;
        }
        if (fault_) {
            fault_(move.to);
        }
        if (!staged_[i]) {
            switch (detail::link_new(move.from, move.to)) {
            case Link::made:
                how_[i] = How::linked;
                // The old name may lead to another file than when it was read.
                if (move.before && workspace::read_text_if_exists(move.to) != move.before) {
                    out_.blocked.push_back(drifted(i));
                }
                return;
            case Link::none: // who imports it is written before, and the rename has to be sure
                if (const auto refused = detail::rename_refused(move.from)) {
                    out_.blocked.push_back(
                        {i,
                         core::path_beneath(root_, move.from) +
                             " can have no second name on this disk, and cannot be renamed: " +
                             refused.message(),
                         "close the program that has it open, then make the same call again"});
                    return;
                }
                how_[i] = How::renamed;
                return;
            case Link::across:
                staged_[i] = copy_of(move);
                out_.copied.push_back(i);
                break;
            case Link::taken:
                break;
            }
        }
        if (!staged_[i] || !staged_[i]->place()) {
            out_.blocked.push_back({i,
                                    core::path_beneath(root_, move.to) +
                                        " is there already, and nothing is overwritten",
                                    "name another path, or move what is there away first"});
            return;
        }
        how_[i] = How::copied;
        staged_[i].reset();
    }

    /// The new names are on the disk before an old one goes.
    void settle() const {
        std::set<fs::path> directories;
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (how_[i] == How::linked) {
                directories.insert(moves_[i].to.parent_path());
            }
        }
        std::ranges::for_each(directories, detail::settle_names);
    }

    /// The new files go, but for one that somebody wrote to since or has open, or whose old one is
    /// not there: those are told.
    void take_back() {
        staged_.clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            const auto& move = moves_[i];
            if (how_[i] == How::linked || how_[i] == How::copied) {
                if (auto left = detail::take_away(root_, {move.to, move.text()},
                                                  {move.from, move.before}, wait_)) {
                    out_.left.push_back(std::move(*left));
                }
            }
        }
    }

    /// The old file goes. Why not; nullopt: it is gone.
    std::optional<MoveOutcome::Left> finish(std::size_t i) {
        const auto& move = moves_[i];
        if (how_[i] == How::respelled) {
            return std::nullopt;
        }
        if (how_[i] == How::renamed) {
            const auto refused = detail::move_new(move.from, move.to);
            return refused ? std::optional(MoveOutcome::Left{
                                 move.from,
                                 "it cannot be renamed to " + core::path_beneath(root_, move.to) +
                                     ", which its imports name now: " + refused.message()})
                           : std::nullopt;
        }
        if (how_[i] == How::was_there) {
            out_.there.push_back(i);
        }
        // Another process may make the same move, find who imports the file written, and take back
        // the new one, which is ours as well. Then it is put there again.
        constexpr int rounds = 3;
        for (int round = 1;; ++round) {
            auto left = detail::take_away(root_, {move.from, move.before}, {move.to, move.text()},
                                          wait_, fault_);
            if (!left || round == rounds || left->path != move.from || detail::is_there(move.to) ||
                !place_again(i)) {
                return left;
            }
        }
    }

    bool place_again(std::size_t i) {
        const auto& move = moves_[i];
        try {
            directories_.make();
            directories_.make_for(move.to);
            directories_.keep(out_.left);
            const auto link = move.changes() ? Link::across : detail::link_new(move.from, move.to);
            return link == Link::made || link == Link::taken || copy_of(move)->place();
        } catch (const core::Error&) { // then it stays, and is told
            return false;
        }
    }

    /// Each name once, a directory's for all that is in it.
    void respell() {
        std::map<fs::path, fs::path> names;
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (how_[i] == How::respelled) {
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
    std::set<fs::path> old_paths_;
    std::set<detail::FileId> old_files_;
    std::vector<std::unique_ptr<detail::StagedFile>> staged_;
    std::vector<How> how_;
    bool wait_ = true; // as take_away() has it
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
