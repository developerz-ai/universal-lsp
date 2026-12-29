// What an import of a script takes, through every file that hands it on: ECMAScript says which one
// that is. A name of the module's own goes before any that an `export *` has, and what no file here
// says, a module that is not indexed or a default without a name, is not told.
#ifndef ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP
#define ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/named_files.hpp"

#include <compare>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// The definition at the top of `file` that is called `name` there; extract::kWholeModule: all of
/// the file.
struct Exported {
    std::uint32_t file = 0;
    std::string_view name;

    friend auto operator<=>(const Exported&, const Exported&) = default;
};

/// What the module calls the name that `imports.bound_names[at]`, of import `import`, binds:
/// `default`, extract::kWholeModule, or a name of its own.
std::string_view exported_item(const analysis::extract::FileFacts& facts, std::uint32_t import,
                               std::uint32_t at);

/// One question. Borrows the snapshot and `root`, the workspace's.
class ScriptExports {
public:
    ScriptExports(const IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// What import `import` of `file`, whose facts those are, takes as `item`: one definition or
    /// module, several where two `export *` or two ways to it disagree, none where it is not told.
    std::set<Exported> of(const analysis::extract::FileFacts& facts, std::uint32_t file,
                          std::uint32_t import, std::string_view item);

private:
    using Asked = std::pair<std::uint32_t, std::string_view>;

    void follow(const analysis::extract::FileFacts& facts, std::uint32_t file, std::uint32_t import,
                std::string_view item);
    void look(std::uint32_t file, std::string_view item);

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::map<std::uint32_t, NamedFiles> named_;
    std::vector<Asked> next_;
    std::set<Asked> asked_; // a barrel may hand on itself
    std::set<Exported> found_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP
