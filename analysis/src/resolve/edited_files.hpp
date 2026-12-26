// The files given since the last batch was resolved. What those import is resolved with the
// next one: until then any of them may import any file, and show its names to others.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_EDITED_FILES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_EDITED_FILES_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <optional>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

/// What files show of those they import to whoever looks through them.
struct PassedOn {
    bool all = false;
    FlatSet<Sid> names;
};

/// Adds what `importer` shows: of `file`, or of any where that is not known.
void pass_on(Workspace& ws, FileId importer, std::optional<FileId> file, PassedOn& out);

class EditedFiles {
public:
    void add(FileId file) {
        files_.insert(file);
        unread_.push_back(file);
    }

    void clear() { *this = {}; }

    const FlatSet<FileId>& files() const { return files_; }

    /// By all of them together, each read once, however many ask.
    const PassedOn& passed_on(Workspace& ws);

private:
    FlatSet<FileId> files_;
    std::vector<FileId> unread_; // one given twice has another text now
    PassedOn passed_on_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_EDITED_FILES_HPP
