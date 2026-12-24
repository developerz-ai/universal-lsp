// Tells the system which files a scan reads next, so that a disk fetches many at once: a
// thread that asks for a file only when it reads it waits for each of them. 22,000 files that
// were in no cache took 23 s, and 1.5 s told 128 ahead; from the cache it costs 0.1 s more.
#ifndef ULSP_ENGINE_SRC_INDEX_FILES_AHEAD_HPP
#define ULSP_ENGINE_SRC_INDEX_FILES_AHEAD_HPP

#include "engine/core/handles.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace ulsp::indexer {

class FilesAhead {
public:
    explicit FilesAhead(const std::filesystem::path& root);

    /// Called for each file a scan reads, in order, before it does: tells of the next ones
    /// that `reads(file)` says it will.
    template <class Reads>
    void before(std::uint32_t file, const IndexSnapshot& snap, Reads&& reads) {
        if (file < told_) {
            --ahead_;
        } else {
            told_ = file + 1; // read at once: nothing to tell
        }
        for (; ahead_ < window && told_ < snap.files().size(); ++told_) {
            if (reads(told_)) {
                fetch(snap.files()[told_]->path);
                ++ahead_;
            }
        }
    }

    /// Opened as the reader opens it (core::MappedFile::open_beneath). False: it would refuse
    /// `path` (a link, no plain file), or this system cannot be told.
    bool fetch(const std::string& path) const;

private:
    static constexpr std::size_t window = 128;

#if defined(__linux__)
    core::UniqueFd root_;
#endif
    std::uint32_t told_ = 0; // every file before it was read or told of
    std::size_t ahead_ = 0;  // told of and not read yet
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILES_AHEAD_HPP
