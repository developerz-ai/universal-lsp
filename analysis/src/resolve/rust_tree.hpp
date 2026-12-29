// The tree of modules that the `mod`s of a crate make of its files (RustTree), for RustLinks: read
// from the facts as it is asked, each file once, and nothing that no `mod` says.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP

#include "analysis/resolve/rust_taken.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// SymRef, in order: a definition, or, with kNone, the module that a file is.
using RustItem = std::pair<FileId, std::uint32_t>;

class RustTree {
public:
    explicit RustTree(RustFiles& files) : files_(files) {}

    /// The roots of the crates that `file` may be of; none where nothing says.
    const std::vector<FileId>& roots(FileId file);
    bool is_root(FileId file) const;
    /// The modules around those.
    std::set<RustItem> above(const std::set<RustItem>& modules);
    /// Whether `module` is `around` or in it.
    bool inside(RustItem module, RustItem around);
    /// The files that `mod till;`, definition `def` of `file`, may be.
    std::set<RustItem> files_of(FileId file, std::uint32_t def);
    /// The module around each `use` of `file`.
    const std::vector<std::uint32_t>& modules_of(FileId file);
    /// Whether `use` row `row`, in module `in`, stands in a block of a function there.
    static bool in_a_block(const extract::FileFacts& facts, RustItem in, std::uint32_t row);
    /// The `use`s among the items of module `in`, not those in a block. `outside`: that somebody
    /// who is not in there sees.
    std::vector<std::uint32_t> uses_in(RustItem in, bool outside);
    /// Whether a macro called among the items of `module` may write any item there: `cfg_if!`.
    bool writes_items(RustItem module);

private:
    /// By file, the modules that a `mod till;` for it is in.
    using Declared = std::map<FileId, std::set<RustItem>>;

    const std::set<RustItem>& parents_of(FileId file);
    /// What the `mod`s of `file` declare.
    const Declared& declared_in(FileId file);
    /// What those of the files do whose modules lie in `dir`, or, `beside`, of all in it.
    const Declared& declared_for(std::string_view dir, bool beside);
    std::vector<FileId> owners_in(std::string_view dir);
    std::optional<FileId> at(std::string_view dir, std::string_view base);

    RustFiles& files_;
    std::map<FileId, std::vector<FileId>> roots_;
    Declared parents_;
    std::map<FileId, Declared> declared_;                      // declared_in()
    std::map<std::pair<std::string, bool>, Declared> folders_; // declared_for()
    std::map<FileId, std::vector<std::uint32_t>> around_;      // modules_of()
    std::map<FileId, std::set<std::uint32_t>> writers_;        // writes_items()
};

/// `mod till;`, whose items are in a file.
bool rust_out_of_line(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
