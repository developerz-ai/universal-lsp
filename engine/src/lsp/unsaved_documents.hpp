// The open documents whose text the index has not, and where their code writes a name. A file that
// was changed and not saved is one, and so is one that was never saved at all, or was deleted while
// it is open: the index has nothing of those.
#ifndef ULSP_ENGINE_SRC_LSP_UNSAVED_DOCUMENTS_HPP
#define ULSP_ENGINE_SRC_LSP_UNSAVED_DOCUMENTS_HPP

#include "lsp/asked.hpp"
#include "lsp/may_mean.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

struct Unsaved {
    ViewPtr view;
    std::string relative;
    /// In the snapshot; nullopt: the index has no such file.
    std::optional<std::uint32_t> file;
};

/// Those of `folder`, whose index is `snap`: every open text that it has not, be there a file of it
/// or none. Whoever goes by the graph and has to look at what is typed asks here. One with a file
/// may have no language by now, binary or too large as it is: it has nothing of what was indexed.
std::vector<Unsaved> unsaved_documents(Service& service, const FolderPtr& folder,
                                       const indexer::IndexSnapshot& snap);
/// Those of them in a language which sees what one of `language` defines.
std::vector<Unsaved> unsaved_documents(Service& service, const FolderPtr& folder,
                                       const indexer::IndexSnapshot& snap,
                                       std::string_view language);

/// Whether one of `documents` shows file `file` of the snapshot with another text than it has.
bool shown_otherwise(const std::vector<Unsaved>& documents, std::uint32_t file);

/// What those of `ask`'s folder that are in its language family call the types and modules which
/// the index has not, or has by another name.
std::set<std::string, std::less<>> new_types(const Asked& ask);

/// A request about `document`, one of `folder`, whose index is `snap`.
Asked asked_of(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
               const Unsaved& document, const std::stop_token& stop);

/// A place where the code of a document writes a name.
struct Spelled {
    enum class How : std::uint8_t {
        bare,   // `run`
        member, // `x.run`, `x::run`
        key,    // `{ run: 1 }`, `f(run=1)`
        quoted, // `other: "Item"`, `class_name: "Item"`: a string that names a type
    };

    Cursor cursor;
    How how = How::bare;
    Behind behind; // of a `member`; views of the text
    /// `{ run }`, a variable or an import and the member of what is made or taken apart by it.
    bool shorthand = false;
    /// `module.exports = { run }`, `return M`: other files have it by this name.
    bool handed_out = false;
};

/// Each of those of `name`, in the order of the text. None in a comment, and in a string only what
/// names a type. `ask` has a snapshot.
std::vector<Spelled> spelled_in(Asked& ask, std::string_view name);

/// Whether byte `at` of the document is in a string, and no code in one.
bool in_a_string(const analysis::parse::TreeHandle& tree, std::uint32_t at);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_UNSAVED_DOCUMENTS_HPP
