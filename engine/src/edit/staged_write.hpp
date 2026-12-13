// One file's replacement, staged complete beside it and then published with one
// rename. Private to engine/src/edit.
//
// Publishing over a file that another program saved meanwhile must not lose
// that save. Where the system can swap two names (Linux, macOS, NTFS), the file
// that comes out is compared with the one the edit was planned on, and goes
// back when it differs. Two windows remain. A filesystem without a swap has
// the moment between the last check and the rename. Everywhere, a program that
// opened the file before the swap and writes into it afterwards, in place,
// writes into the old file.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP

#include "engine/core/error.hpp"
#include "engine/edit/text_edit.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "staged_swap.hpp"
#include "workspace/read_text.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace ulsp::edit::detail {

/// A replacement complete beside its file, access rules included: everything
/// that can be refused has been.
class StagedWrite {
public:
    StagedWrite(const fs::path& path, std::string_view text) : path_(path) {
        std::error_code ec;
        // The file whose access rules the new one takes: a symlink's target.
        std::optional<fs::path> original = fs::canonical(path, ec);
        if (ec == std::errc::no_such_file_or_directory) {
            original.reset();
        } else if (ec) {
            cannot("inspect", path, ec.value(), "check the file and its directory are accessible");
        }
        staged_ = std::make_unique<StagedFile>(path, text, original);
    }

    /// Replaces whatever is there.
    void publish() { staged_->rename_over(); }

    /// Replaces the file, which must still hold `before` under the access rules
    /// the staged `after` took. False when it does not: the newer file is then
    /// (still) in place. `fault` runs between a check and the swap after it.
    bool publish_over(std::string_view before, std::string_view after, const ReplaceFault& fault) {
        if (workspace::read_text_if_exists(path_) != before || !staged_->target_unchanged()) {
            return false;
        }
        const auto ours = staged_->held();
        switch (exchange(fault)) {
        case Swap::drifted:
            return false;
        case Swap::unsupported:
            publish();
            return true;
        case Swap::done:
            break;
        }
        try {
            if (staged_->holds_original(before)) {
                staged_.reset(); // the old file
                return true;
            }
            put_back(ours, after, fault);
            staged_.reset();
            return false;
        } catch (const core::Error& e) {
            staged_->keep(); // it may be the only copy of somebody's save
            throw core::IoError("edit::atomic_write",
                                e.problem() + "; a copy is kept in " + staged_->path().string(),
                                "compare the two, then remove the copy");
        }
    }

private:
    Swap exchange(const ReplaceFault& fault) {
        if (fault) {
            fault(path_);
        }
        return staged_->exchange();
    }

    /// The file held now was saved since the check, so it goes back. What comes
    /// out is the staged file, the only one ever removed, and only as it was
    /// made: under new access rules it is kept, with the save in place. With a
    /// new text it is a newer save, as any other file is, and goes back in turn,
    /// at most twice. Whichever file is held at the end is kept.
    void put_back(Held placed, std::string_view after, const ReplaceFault& fault) {
        bool two_saves = false;
        for (int round = 0; round < 3; ++round) {
            const auto saved = staged_->held();
            if (exchange(fault) != Swap::done) {
                break;
            }
            if (staged_->held() == placed && (round > 0 || staged_->has_text(after))) {
                if (round == 0 && staged_->has_staged_access()) {
                    return;
                }
                break;
            }
            placed = saved;
            two_saves = true;
        }
        // The one written last stays: the other may have been written to in place.
        std::error_code ignored;
        if (two_saves &&
            fs::last_write_time(staged_->path(), ignored) > fs::last_write_time(path_, ignored)) {
            staged_->exchange();
        }
        throw core::IoError("edit::atomic_write",
                            path_.string() + " kept changing while its text was put back",
                            replace_fix);
    }

    fs::path path_;
    std::unique_ptr<StagedFile> staged_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGED_WRITE_HPP
