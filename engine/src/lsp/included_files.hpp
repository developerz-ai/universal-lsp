// Which files a text of C or C++ takes in, by the rule that the resolver has for the index: of a
// document that shows another text than was indexed the index does not say it.
#ifndef ULSP_ENGINE_SRC_LSP_INCLUDED_FILES_HPP
#define ULSP_ENGINE_SRC_LSP_INCLUDED_FILES_HPP

#include "analysis/resolve/import_files.hpp"
#include "lsp/navigation.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

enum class Includes : std::uint8_t { no, perhaps, yes };

/// What was read of the paths of a folder serves each question.
class IncludedFiles {
public:
    IncludedFiles(Service& service, FolderPtr folder, indexer::SnapshotPtr snap,
                  std::stop_token stop)
        : service_(service), folder_(std::move(folder)), snap_(std::move(snap)),
          stop_(std::move(stop)) {}

    /// Whether the file `path`, whose text says `facts`, includes `header`, or a file that does.
    /// Perhaps: not by what is here, and it includes something that is not.
    Includes has(std::string_view path, const FileFacts& facts, std::string_view header);

    using Paths = std::set<std::string, std::less<>>;

    /// All that it includes, and that those do.
    Paths all(std::string_view path, const FileFacts& facts);

private:
    /// has(), which adds to `seen` what it comes by.
    Includes follow(std::string_view path, const FileFacts& facts, std::string_view header,
                    Paths& seen);
    const analysis::resolve::ImportFiles& files();
    /// Of the document that shows it, or as it was indexed; null: it is neither.
    const FileFacts* facts_of(std::string_view path);

    Service& service_;
    FolderPtr folder_;
    indexer::SnapshotPtr snap_;
    std::stop_token stop_;
    std::unique_ptr<analysis::resolve::ImportFiles> files_; // once asked
    std::vector<ViewPtr> shown_;                            // whose facts are read
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_INCLUDED_FILES_HPP
