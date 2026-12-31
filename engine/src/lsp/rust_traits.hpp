// Which trait an `impl` is of, where one of the two is typed and not saved. The index says it of
// the text that it has read; here the path says it, followed module by module as the resolver does
// (analysis/resolve/rust_taken.hpp), over what the open documents show and the files of the index.
#ifndef ULSP_ENGINE_SRC_LSP_RUST_TRAITS_HPP
#define ULSP_ENGINE_SRC_LSP_RUST_TRAITS_HPP

#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/files_now.hpp"
#include "lsp/unsaved_documents.hpp"

#include <map>
#include <memory>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Of one folder, whose index is `snap`. What a path means is worked out once.
class RustTraits {
public:
    RustTraits(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
               std::stop_token stop);
    ~RustTraits();
    RustTraits(const RustTraits&) = delete;
    RustTraits& operator=(const RustTraits&) = delete;
    RustTraits(RustTraits&&) = delete;
    RustTraits& operator=(RustTraits&&) = delete;

    /// Whether one of the two, `load` of `impl Load for Store`, is of the trait that has the other.
    Fit implements(const Def& a, const Def& b);

    /// Whether `of` stands in the `impl` of a trait.
    static bool in_an_impl(const Def& of);

    /// Whether one of `documents` has other `use`s than its file had when it was indexed: the path
    /// of an `impl` in a file that nobody touched may lead through them, `impl api::Load for
    /// Store`.
    static bool lead_elsewhere(const std::vector<Unsaved>& documents,
                               const indexer::IndexSnapshot& snap, const std::stop_token& stop);

private:
    class Paths;

    struct Meant {
        /// Several: an `#[cfg]` says which. None: it is a library's, or it is not told.
        std::vector<Symbol> traits;
        bool untold = false; // it may be something that no text here says
    };

    Fit of_trait(const Def& method, const Def& required);
    /// The trait whose `impl` has `method`.
    const Meant& meant(const Def& method);

    std::stop_token stop_;
    Context ctx_; // of no document
    FilesNow files_;
    std::unique_ptr<Paths> paths_;
    std::map<EndKey, Meant> known_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RUST_TRAITS_HPP
