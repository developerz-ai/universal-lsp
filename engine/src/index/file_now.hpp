// A file as an answer that writes has to read it: its text now, what was extracted of that, and
// which of its definitions is which of the index's. Who asks the index for the places of a file
// that an editor shows, or leaves the file out because it is no longer what was indexed, renames a
// half.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_NOW_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_NOW_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_text.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

/// As it was indexed, or as an editor shows it (NameScan::buffer, NameScan::buffer_facts).
class FileNow {
public:
    using Row = analysis::index::Row;

    /// The first two must outlive it. `text`: what the file has, for who read it already.
    FileNow(const IndexSnapshot& snap, const NameScan& scan, std::uint32_t file)
        : FileNow(snap, scan, file, FileText(scan, snap.files()[file]->path)) {}

    FileNow(const IndexSnapshot& snap, const NameScan& scan, std::uint32_t file, FileText text);

    /// Views into it, so it stays where it is.
    FileNow(const FileNow&) = delete;
    FileNow& operator=(const FileNow&) = delete;

    /// Empty of a file that is gone.
    std::string_view text() const noexcept { return text_.view(); }

    const core::Hash128& content() const noexcept { return content_; }

    /// What was extracted of text(), its definitions and imports at least
    /// (analysis::graph::ExtractedFile::surface). Null where nobody did: the disk has another one
    /// by now, or the editor's was not parsed.
    const analysis::extract::FileFacts* surface() const noexcept { return surface_; }

    /// The same with its references, which are read from the index once the first asks.
    const analysis::extract::FileFacts* facts();

    /// Where it is prose; nothing of what an editor shows, whose extraction does not keep it.
    std::optional<analysis::extract::ProseMap> prose() const;

    /// Definition `row` of the index in both; kNone: it is there no longer.
    std::uint32_t def_of(Row row) const;

private:
    const IndexSnapshot& snap_;
    std::uint32_t file_;
    FileText text_;
    core::Hash128 content_{};
    const analysis::extract::FileFacts* surface_ = nullptr;
    std::shared_ptr<const analysis::extract::FileFacts> facts_;
    std::optional<analysis::FlatMap<Row, std::uint32_t>> defs_; // of another text than was indexed
};

/// The facts of a file that most of a scan does without: read once the first asks.
class FactsNow {
public:
    /// The first two must outlive it.
    FactsNow(const IndexSnapshot& snap, const NameScan& scan, std::uint32_t file)
        : snap_(snap), scan_(scan), file_(file) {}

    /// Those of `text`, which the file had a moment ago; null as of FileNow::facts(), or where it
    /// has another by now.
    const analysis::extract::FileFacts* of(std::string_view text) {
        if (!now_) {
            now_.emplace(snap_, scan_, file_);
        }
        return now_->text() == text ? now_->facts() : nullptr;
    }

private:
    const IndexSnapshot& snap_;
    const NameScan& scan_;
    std::uint32_t file_;
    std::optional<FileNow> now_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_NOW_HPP
