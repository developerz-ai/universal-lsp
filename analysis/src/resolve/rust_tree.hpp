// The tree of modules that the `mod`s of a crate make of its files (RustTree), for rust_taken():
// read from the facts as it is asked, and nothing that no `mod` says.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP

#include "analysis/resolve/rust_taken.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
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

private:
    const std::set<RustItem>& parents_of(FileId file);
    std::set<RustItem> declaring(FileId file, FileId by);
    std::vector<FileId> owners_in(std::string_view dir);
    std::optional<FileId> at(std::string_view dir, std::string_view base);

    RustFiles& files_;
    std::map<FileId, std::vector<FileId>> roots_;
    std::map<FileId, std::set<RustItem>> parents_;
    std::map<FileId, std::vector<std::uint32_t>> around_; // modules_of()
};

/// `mod till;`, whose items are in a file.
bool rust_out_of_line(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
