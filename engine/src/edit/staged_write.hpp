// One file's replacement, staged complete beside it and then published with one
// rename. Private to engine/src/edit.
//
// Publishing over a file that another program saved meanwhile must not lose
// that save. So the two swap names in one step (Linux, macOS, NTFS). Where the disk
// cannot (NFS, a drive of Windows under WSL), the old file is taken out and the new
// one gets the name by a link, which takes nobody's: for a moment nothing has it. A
// disk that has neither (exFAT) is not written to. The file that comes out is compared
// with the one the edit was planned on, and goes back when it differs, or when a
// program has it open for writing. One window remains, where no system tells the latter
// (macOS, NFS): what such a program writes from then on is in the old file.
//
// The old file stays staged until the StagedWrite ends, so that a write of many
// files which stops at one can put the others back: the very files, by the same
// swap, and never over a save that came in between. One that cannot go back is the
// only one there is of it: it is kept where it is, and the error has the path.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP

#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "staged_swap.hpp"
#include "staging_record.hpp"
#include "workspace/read_text.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace ulsp::edit::detail {

ReplaceOutcome replace_for_move(std::span<const Replacement> files, const ReplaceFault& fault,
                                const fs::path& root, const std::function<bool()>& place);

/// A replacement complete beside its file, access rules included: everything
/// that can be refused has been.
class StagedWrite {
public:
    /// `tag` and `root` as for StagedFile.
    StagedWrite(const fs::path& path, std::string_view text, const std::string& tag = {},
                const fs::path& root = {}, bool strict = false)
        : path_(path), strict_(strict) {
        if (strict) {
            staged_ = std::make_unique<StagedFile>(path, text, path, tag, root, true);
            return;
        }
        std::error_code ec;
        // The file whose access rules the new one takes: a symlink's target.
        std::optional<fs::path> original = fs::canonical(path, ec);
        if (ec == std::errc::no_such_file_or_directory) {
            original.reset();
        } else if (ec) {
            cannot("inspect", path, ec.value(), "check the file and its directory are accessible");
        }
        staged_ = std::make_unique<StagedFile>(path, text, original, tag, root);
    }

    /// Replaces whatever is there.
    void publish() { staged_->rename_over(); }

    /// Replaces the file, which must still hold `before` under the access rules
    /// the staged `after` took, and holds on to the old one. False when it does not:
    /// the newer file is then (still) in place. `fault` runs between a check and the
    /// swap after it. Throws IoError, the old file in place again, where a program has that open
    /// for writing. Throws IoError where the disk has neither a swap nor second names, and for a
    /// link where it has no swap, as for each on Windows: replaced, neither could be put back for
    /// certain.
    bool publish_over(std::string_view before, std::string_view after, const ReplaceFault& fault) {
        if (workspace::read_text_if_exists(path_) != before || !staged_->target_unchanged()) {
            return false;
        }
        placed_ = staged_->held();
        bool busy = false;
        const auto is_the_old_one = [&] {
            busy = staged_->is_written_to(); // before it is read: nobody does so after that
            return !busy && staged_->holds_original(before);
        };
        if (fault) {
            fault(path_);
        }
        if (strict_ && !staged_->target_replaceable()) {
            return false;
        }
        const auto swap = [&] {
            try {
                return staged_->exchange();
            } catch (const core::Error& e) {
                if (retained()) {
                    keep_copy(e);
                }
                throw;
            }
        };
        switch (swap()) {
        case Swap::drifted:
            return false;
        case Swap::unsupported:
            refuse_link();
            if (replace_by_link(is_the_old_one)) {
                return true;
            }
            break;
        case Swap::done:
            in_doubt_ = true;
            try {
                if (is_the_old_one()) {
                    in_doubt_ = false;
                    return true;
                }
                put_back(placed_, after, fault);
                staged_.reset();
            } catch (const core::Error& e) {
                keep_copy(e);
            }
        }
        if (busy) {
            refuse_open();
        }
        return false;
    }

    /// Undoes a publish_over that returned true. False when the file was saved since: that save
    /// is in place, and what it was made from was the new text. Throws IoError when the old file
    /// cannot go back, where a program has the new one open for writing, which stays for that, or
    /// somebody removed the new one, which is no word on the old: it is kept.
    bool take_back(std::string_view before, std::string_view after, const ReplaceFault& fault) {
        try {
            if (const auto now = text_in_place(); now != after) {
                return now == before; // somebody took it back already
            }
            bool busy = false;
            const auto is_the_new_one = [&] {
                busy = staged_->is_written_to(); // as in publish_over()
                return !busy && is_placed(after);
            };
            const auto old = staged_->held();
            auto swapped = exchange(fault);
            if (swapped == Swap::unsupported) {
                swapped = staged_->exchange_by_link(is_the_new_one);
                if (busy) {
                    refuse_open();
                }
                if (swapped != Swap::unsupported) {
                    staged_.reset(); // the new text, or the old one where somebody has saved since
                    return swapped == Swap::done;
                }
            }
            if (swapped != Swap::done) {
                throw core::IoError("edit::atomic_write",
                                    core::path_to_utf8(path_) +
                                        " is another kind of file since it was written",
                                    replace_fix);
            }
            if (is_the_new_one()) {
                staged_.reset(); // the new text
                return true;
            }
            put_back(old, before, fault);
            if (busy) {
                refuse_open();
            }
            staged_.reset();
            return false;
        } catch (const core::Error& e) {
            keep_copy(e);
        }
    }

    /// Whether publish_over() threw with the old file out of its place, and what is there now may
    /// have been made from the new text, or is nothing.
    bool in_doubt() const noexcept { return in_doubt_; }

    bool retained() const noexcept { return strict_ && staged_ && staged_->retained(); }

    void finish(std::string_view before) {
        if (!strict_) {
            return;
        }
        const auto receipt = staged_->path().parent_path();
        try {
            if (!staged_->holds_original(before)) {
                throw core::IoError("edit::move_files",
                                    "the displaced original changed after publication",
                                    "compare it with the replacement before removing it");
            }
        } catch (const core::Error& e) {
            keep_copy(e);
        }
        staged_.reset();
        std::error_code error;
        const auto status = fs::symlink_status(receipt, error);
        if (status.type() != fs::file_type::not_found &&
            error != std::errc::no_such_file_or_directory) {
            throw core::IoError("edit::move_files",
                                "replacement cleanup could not be verified at " +
                                    core::path_to_utf8(receipt),
                                "check the retained path, settle, then retry");
        }
    }

private:
    std::string text_in_place() const {
        auto now = workspace::read_text_if_exists(path_);
        if (!now) {
            throw core::IoError("edit::atomic_write",
                                core::path_to_utf8(path_) + " is gone since it was written",
                                replace_fix);
        }
        return *std::move(now);
    }

    /// Whether what is held is the file that publish_over() has put in place, as it was then.
    bool is_placed(std::string_view text) const {
        return staged_->held() == placed_ && staged_->has_text(text) &&
               staged_->has_staged_access();
    }

    /// What publish_over() does on a disk that has no swap.
    template <class Proof>
    bool replace_by_link(const Proof& is_the_old_one) {
        try {
            const auto swapped = staged_->exchange_by_link(is_the_old_one);
            if (swapped == Swap::unsupported) {
                cannot_swap(path_);
            }
            return swapped == Swap::done;
        } catch (const core::Error& e) {
            if (retained()) {
                keep_copy(e);
            }
            if (staged_->held() == placed_) {
                throw; // the new text alone is held
            }
            std::error_code ignored; // then it is not there either
            in_doubt_ = !fs::exists(fs::symlink_status(path_, ignored));
            keep_copy(e);
        }
    }

    [[noreturn]] void refuse_open() const {
        throw core::IoError("edit::atomic_write",
                            core::path_to_utf8(path_) +
                                " is open in a program that may still write to it",
                            "let that end, then make the same edit again");
    }

    void refuse_link() const {
        std::error_code ignored; // then it is none
        if (fs::is_symlink(path_, ignored)) {
            throw core::IoError("edit::atomic_write",
                                core::path_to_utf8(path_) +
                                    " is a symbolic link, and could not be put back here",
                                "edit the file it leads to");
        }
    }

    /// What is held may be the only copy of somebody's save, or of the old file.
    [[noreturn]] void keep_copy(const core::Error& e) {
        staged_->keep();
        std::error_code ignored; // then it is not there either
        if (!strict_ && !fs::exists(fs::symlink_status(staged_->path(), ignored))) {
            throw core::IoError("edit::atomic_write", e.problem(), e.fix());
        }
        throw core::IoError("edit::atomic_write",
                            e.problem() + "; a copy is kept in " +
                                core::path_to_utf8(staged_->path()),
                            "compare the two, then remove the copy");
    }

    Swap exchange(const ReplaceFault& fault) {
        if (fault) {
            fault(path_);
        }
        return staged_->exchange();
    }

    /// The file held now was saved since the check, so it goes back. When what
    /// comes out is the file put there last, not written to since, what is in
    /// place is the newest. Anything else is a newer save and goes back in turn,
    /// at most twice, for a program that never stops saving.
    /// `Held` only decides whether to go on, and never to remove a file: that is
    /// done to the staged one alone, its text and access rules read again.
    /// Whichever other file is held at the end is kept.
    void put_back(Held placed, std::string_view text, const ReplaceFault& fault) {
        for (int round = 0; round < 3; ++round) {
            const auto saved = staged_->held();
            if (exchange(fault) != Swap::done) {
                break;
            }
            const bool busy = staged_->is_written_to(); // before it is read
            if (staged_->held() == placed && (round > 0 || staged_->has_text(text))) {
                in_doubt_ =
                    in_doubt_ && round > 0; // else nobody has made anything from the new text
                if (round == 0 && !busy && staged_->has_staged_access()) {
                    return;
                }
                break;
            }
            placed = saved;
        }
        throw core::IoError(
            "edit::atomic_write",
            core::path_to_utf8(path_) + " kept changing while its text was put back", replace_fix);
    }

    fs::path path_;
    std::unique_ptr<StagedFile> staged_;
    Held placed_{}; // the file that publish_over put in place
    bool in_doubt_ = false;
    bool strict_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
