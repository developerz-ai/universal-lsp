// The records of a workspace's files, by id. One of a saved workspace (Saved) is read when
// somebody first asks for the file: a change of one file asks for a few hundred of 27,000.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORDS_HPP

#include "file_record.hpp"

#include <cstddef>
#include <memory>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

class FileRecords {
public:
    explicit FileRecords(Workspace& ws) : ws_(ws) {}

    /// Not live for an id whose file is gone, or has no facts yet. The record stays where it is.
    FileRecord& operator[](FileId file) {
        auto& record = records_[file];
        if (record == nullptr) {
            record = read(file);
        }
        return *record;
    }

    /// The same of a file somebody asked for; null of one that nobody did.
    const FileRecord* known(FileId file) const { return records_[file].get(); }

    /// One past the largest id there may be a record of.
    std::size_t size() const noexcept { return records_.size(); }

    void resize(std::size_t files) { records_.resize(files); }

private:
    /// What the workspace's cache saved of it; an empty one of a file it does not have.
    std::unique_ptr<FileRecord> read(FileId file);

    Workspace& ws_;
    std::vector<std::unique_ptr<FileRecord>> records_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FILE_RECORDS_HPP
