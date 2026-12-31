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
#include <string>
#include <string_view>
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
    was_there, // from a call that was stopped, or one more name of the old file
    respelled, // it is the old one, whose name is written anew at the end
    renamed,   // the same already, for it can have no second name and nobody imports it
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
          records_(moves.size()), how_(moves.size(), How::not_yet), alone_(moves.size()),
          made_(moves.size()), renamed_(moves.size()) {}

    MoveOutcome run() {
        clear();
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            old_paths_.insert(moves_[i].from);
            if (const auto id = detail::file_id(moves_[i].from)) {
                old_files_.insert(*id);
                if (!detail::has_other_name(moves_[i].from)) {
                    alone_[i] = *id;
                }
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
        auto written = replace_files(edits_, fault_, root_);
        for (auto& problem : written.blocked) {
            out_.blocked.push_back(of_ours(std::move(problem)));
        }
        if (!out_.blocked.empty()) {
            take_back();
            return std::move(out_);
        }
        out_.moved = true;
        out_.written = written.written;
        if (auto& failed = written.failed) {
            out_.failed = of_ours(std::move(*failed));
            for (auto& each : written.left) {
                out_.stuck.push_back(of_ours(std::move(each)));
            }
            for (std::size_t i = 0; i < moves_.size(); ++i) {
                leave_record(i); // the same call goes on by them
            }
            directories_.keep(out_.left);
            return std::move(out_);
        }
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (auto left = finish(i)) {
                out_.left.push_back(std::move(*left));
            }
        }
        detail::find_gone(root_, moves_, alone_, out_.gone);
        respell();
        directories_.keep(out_.left); // now that no record is in them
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

    /// What a call that was killed had staged where this one does, as far as its records and the
    /// disk say that nobody needs it.
    void clear() const {
        std::set<fs::path> dirs;
        for (const auto& each : old_directories_) {
            dirs.insert(each.from);
        }
        for (const auto& move : moves_) {
            dirs.insert(move.from.parent_path());
            dirs.insert(move.to.parent_path());
        }
        for (const auto& edit : edits_) {
            dirs.insert(edit.path.parent_path());
        }
        detail::clear_staged(root_, dirs);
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
        const auto there = detail::held_at(move.to); // before anything is known of it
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
            made_[i] = there;
            records_[i] = std::move(target.records);
            if (!records_[i].empty()) {
                require_way_back(move);
            }
            return;
        case Target::Is::nothing:
            break;
        }
        directories_.make_for(move.to);
        if (move.changes()) {
            detail::require_writable(move.from);
            stage_copy(i);
        }
    }

    /// Stages the new file as one of its own, beside its place. The directory it is staged in stays
    /// when the file is in its place, as the record of who put it there, until the old one goes.
    void stage_copy(std::size_t i) {
        const auto& move = moves_[i];
        require_way_back(move);
        const auto old = move.before
                             ? move.before
                             : workspace::read_text_beneath(root_, detail::below(move.from, root_));
        if (!old) {
            throw core::IoError("edit::move_files",
                                core::path_beneath(root_, move.from) + " is gone from disk",
                                "make the same call again");
        }
        const auto& text = move.after ? *move.after : *old;
        staged_[i] = std::make_unique<detail::StagedFile>(
            move.to, text, move.from,
            detail::staging_tag(detail::Staged::made, *old, text, move.to, move.from), root_);
    }

    /// The old file of a copy is taken out of its place by a rename, and has to go back by one that
    /// replaces nothing. On the disk of the new one the copy itself is put in its place so.
    void require_way_back(const FileMove& move) {
        const auto disk = disk_of(move.from);
        if (disk == disk_of(move.to) || !asked_.insert(disk).second) {
            return;
        }
        if (detail::put_back_refused(root_, move.from.parent_path())) {
            detail::cannot_keep(move.from);
        }
    }

    static std::uint64_t disk_of(const fs::path& file) {
        return detail::file_id(file.parent_path()).value_or(detail::FileId{}).front();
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
            made_[i] = detail::held_at(move.from);
            switch (detail::link_new(root_, move.from, move.to)) {
            case Link::made:
                how_[i] = How::linked;
                // The old name may lead to another file than when it was read, or to a link.
                if (detail::kind_of(move.to) != fs::file_type::regular ||
                    (move.before && workspace::read_text_if_exists(move.to) != move.before)) {
                    out_.blocked.push_back(drifted(i));
                }
                return;
            case Link::none:
                if (!move.before) {
                    rename_alone(i);
                    return;
                }
                [[fallthrough]];
            case Link::across:
                stage_copy(i);
                out_.copied.push_back(i);
                break;
            case Link::taken:
                break;
            }
        }
        if (staged_[i]) {
            made_[i] = staged_[i]->held(); // before anybody else can reach it
        }
        if (!staged_[i] || !staged_[i]->place()) {
            staged_[i].reset(); // it is no record: this file is somebody else's
            taken(i);
            return;
        }
        how_[i] = How::copied;
    }

    void taken(std::size_t i) {
        out_.blocked.push_back({i,
                                core::path_beneath(root_, moves_[i].to) +
                                    " is there already, and nothing is overwritten",
                                "name another path, or move what is there away first"});
    }

    /// Of a file that nothing was planned on, that can have no second name. A copy would not have
    /// what a process that has it open goes on writing, so it is renamed. Its importers would be
    /// without it if the call were stopped then, so it has none, or is not moved.
    void rename_alone(std::size_t i) {
        const auto& move = moves_[i];
        const auto old_path = core::path_beneath(root_, move.from);
        if (const auto importer = detail::who_names(root_, moves_, edits_, move.from);
            !importer.empty()) {
            out_.blocked.push_back(
                {i,
                 old_path + " can have no second name on this disk, and " + importer +
                     " may import it: stopped half way, the move would leave "
                     "one without the other",
                 "move " + old_path + " to " + core::path_beneath(root_, move.to) +
                     " by hand first, then make the same call"});
            return;
        }
        const auto was = detail::file_id(move.from);
        const auto refused = detail::rename_new(root_, move.from, move.to);
        if (refused == std::errc::not_supported) {
            detail::cannot_keep(move.to);
        }
        if (refused == std::errc::file_exists) {
            taken(i);
        } else if (refused) {
            out_.blocked.push_back({i,
                                    old_path +
                                        " can have no second name on this disk, and cannot "
                                        "be renamed: " +
                                        refused.message(),
                                    "close the program that has it open, then make the same call "
                                    "again"});
        } else {
            how_[i] = How::renamed;
            renamed_[i] = detail::file_id(move.to);
            if (detail::kind_of(move.to) != fs::file_type::regular || renamed_[i] != was) {
                out_.blocked.push_back(drifted(i)); // another entry had the old name by then
            }
        }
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

    /// The new files go, but for one that somebody wrote to since, put another in the place of or
    /// has open, or whose old one is not there: those are told.
    void take_back() {
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            const auto& move = moves_[i];
            if (how_[i] == How::linked || how_[i] == How::copied) {
                auto taken = detail::take_away(root_, {move.to, move.text(), made_[i]},
                                               {move.from, move.before}, wait_);
                if (taken.left) {
                    out_.left.push_back(std::move(*taken.left));
                    leave_record(i); // whose it is, for the same call
                }
            } else if (how_[i] == How::renamed) {
                if (detail::file_id(move.to) != renamed_[i]) {
                    out_.left.push_back({move.to, "it is another file by now than the one that " +
                                                      core::path_beneath(root_, move.from) +
                                                      " was renamed to"});
                } else if (const auto refused = detail::rename_new(root_, move.to, move.from)) {
                    out_.left.push_back({move.to, "it cannot go back to " +
                                                      core::path_beneath(root_, move.from) + ": " +
                                                      refused.message()});
                }
            }
            staged_[i].reset(); // the record after the file
        }
    }

    /// The old file goes. Why not; nullopt: it is gone.
    std::optional<MoveOutcome::Left> finish(std::size_t i) {
        const auto& move = moves_[i];
        if (how_[i] == How::respelled || how_[i] == How::renamed) {
            return std::nullopt;
        }
        if (how_[i] == How::was_there) {
            out_.there.push_back(i);
        }
        // Another process may make the same move, find who imports the file written, and take back
        // the new one, which is ours as well. Then it is put there again.
        constexpr int rounds = 3;
        for (int round = 1;; ++round) {
            auto [left, by_somebody] =
                detail::take_away(root_, {move.from, move.before}, {move.to, move.text(), made_[i]},
                                  wait_, fault_, [&] { drop_record(i); });
            if (by_somebody) {
                out_.gone.push_back({i, {}, !detail::is_there(move.to)});
            }
            if (left && left->path == move.from && round != rounds && !detail::is_there(move.to) &&
                place_again(i)) {
                continue;
            }
            if (left) {
                leave_record(i); // the same call takes it away when it can
            } else {
                drop_record(i);
            }
            return left;
        }
    }

    void drop_record(std::size_t i) {
        staged_[i].reset();
        for (const auto& record : records_[i]) {
            std::error_code ignored; // then it is told
            fs::remove(record, ignored);
        }
    }

    /// Leaves it to the next call, if that has a use for it: both files are as they are to be.
    void leave_record(std::size_t i) {
        const auto& move = moves_[i];
        if (staged_[i] && detail::is_there(move.from) &&
            (!move.before || detail::known_text(move.from) == move.before)) {
            staged_[i]->keep();
        }
        staged_[i].reset();
    }

    bool place_again(std::size_t i) {
        const auto& move = moves_[i];
        try {
            directories_.make();
            directories_.make_for(move.to);
            const auto link =
                move.changes() ? Link::across : detail::link_new(root_, move.from, move.to);
            if (link == Link::made || link == Link::taken) {
                return true;
            }
            stage_copy(i);
            how_[i] = How::copied;
            made_[i] = staged_[i]->held();
            const bool placed = staged_[i]->place();
            if (!placed) {
                staged_[i].reset();
            }
            return placed;
        } catch (const core::Error&) { // then it stays, and is told
            return false;
        }
    }

    /// Each name once, a directory's for all that is in it. One with no file in it has its own.
    void respell() {
        std::map<fs::path, fs::path> names;
        const auto add = [&](const fs::path& from, const fs::path& to) {
            for (auto& name : detail::respellings(root_, from, to)) {
                names.emplace(std::move(name.from), std::move(name.to));
            }
        };
        for (const auto& each : old_directories_) {
            add(each.from, each.to);
        }
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (how_[i] == How::respelled) {
                add(moves_[i].from, moves_[i].to);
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
    std::vector<std::vector<fs::path>> records_; // of new files that a stopped call had placed
    std::vector<How> how_;
    std::vector<std::optional<detail::FileId>> alone_; // the old files that had one name
    std::vector<std::optional<detail::Held>> made_; // the new files as this call put or found them
    std::vector<std::optional<detail::FileId>> renamed_; // by rename_alone(), as it left them
    std::set<std::uint64_t> asked_; // the disks that a file can go back on (require_way_back)
    bool wait_ = true;              // as take_away() has it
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
