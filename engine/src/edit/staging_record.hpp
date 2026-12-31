// The record that the name of a staging directory is. By it alone a later call knows, once the
// process that made the directory is gone, what it was for and what in it may go: bytes and a
// prefix say of nothing whose it is. Nothing is written beside, so there is nothing that a kill
// could leave half written.
//   .ulsp-tmp-<what><old>-<new>-<name>-[<to>-]p<process>.<start>-<random>
// `what`:
//   w  the text that a file gets, and after the swap the file that had the name
//   n  a new file; with nothing in it: the file is in its place, and the old one may still be there
//   o  an old file, out of its place until the new one is proven to be there
// <old> and <new> are hashes of the two texts, <name> one of the file's name, and <start> one of
// when the process was started, left out with its dot where the system does not say
// (process_start.hpp). <to> is one of the way from there to the other file of the move: of `o` to
// the new one, for no other with that text does the old one go; of `n` to the old one, for no other
// with that text is the new one made. `w` has none.
//   .ulsp-tmp-<random>  has no record: what is written is in no workspace, or a version before 1.7
//                       wrote it. Nobody but its owner may say what becomes of it.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGING_RECORD_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGING_RECORD_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

enum class Staged : char { written = 'w', made = 'n', old = 'o' };

struct StagingRecord {
    Staged what = Staged::written;
    std::string before;
    std::string after;
    std::string name;
    std::string to; // empty: of a text that is written
    long process = 0;
    std::string start; // empty: not known

    bool was(std::string_view text) const;
    bool becomes(std::string_view text) const;
    /// Whether it is of a file called `file`.
    bool names(const fs::path& file) const;
    /// Whether the file that it is of belongs to `at`, and the other one of the move is `other`.
    bool leads(const fs::path& at, const fs::path& other) const;
};

/// What stands between the prefix and the random end of the name. `file` gives the file's name;
/// `other` is the other file of a move: the new one of an old file, the old one of a new file.
std::string staging_tag(Staged what, std::string_view before, std::string_view after,
                        const fs::path& file, const fs::path& other = {});

/// nullopt: its name has none, or not one of ours.
std::optional<StagingRecord> record_of(const fs::path& staging);

/// Says that this process has a staging directory in hand, for as long as this is there. The number
/// and the start of a process do not: what a call of this one kept on purpose is nobody's any more.
class InHand {
public:
    explicit InHand(std::string staging);
    ~InHand();
    InHand(const InHand&) = delete;
    InHand& operator=(const InHand&) = delete;
    InHand(InHand&&) = delete;
    InHand& operator=(InHand&&) = delete;

private:
    std::string name_;
};

/// Whether the one that made `staging` is at work with it, this process or another one. Another one
/// that has its number is not, where the system tells the two apart by when they were started.
bool at_work(const fs::path& staging, const StagingRecord& of);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGING_RECORD_HPP
