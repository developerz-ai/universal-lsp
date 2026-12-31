// The tree of modules that the `mod`s of a crate make of its files (RustTree), and what each of
// those has by a name, for RustLinks: read from the facts as it is asked, each file once, and
// nothing that no `mod` says.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP

#include "analysis/resolve/rust_taken.hpp"
#include "rust_uses.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// SymRef, in order: a definition, or, with kNone, the module that a file is.
using RustItem = std::pair<FileId, std::uint32_t>;

class RustTree {
public:
    /// One name or glob of a statement, and its row.
    using Use = std::pair<RustUse, std::uint32_t>;

    /// Statements that are seen from the same places.
    struct Uses {
        std::vector<Use> named; // by RustUse::bound
        std::vector<Use> globs;

        std::span<const Use> of(std::string_view name) const;
    };

    /// A block of a function that has some.
    struct Block {
        extract::Span span;
        std::uint32_t module; // the innermost around it
        std::uint32_t outer;  // the innermost such block around it, by place; kNone: none
        Uses uses;
    };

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
    /// The definitions of `file` that are called `name`, wherever in it.
    std::span<const std::uint32_t> called(FileId file, std::string_view name);
    /// The `use`s among the items of module `in`, not those in a block. `outside`: that somebody
    /// who is not in there sees.
    const Uses& uses_in(RustItem in, bool outside);
    /// The blocks of `file`, an outer one before those in it.
    const std::vector<Block>& blocks_of(FileId file);
    /// Those around byte `at` in module `in`, by place, the nearest first.
    std::vector<std::uint32_t> blocks_around(RustItem in, std::uint32_t at);
    /// The `extern crate kit as name;` of root `root`, which names it for all of the crate.
    std::span<const Use> crates_called(FileId root, std::string_view name);
    /// Whether each build has item `def`: no `#[cfg]` is on it, nor on what a macro makes of it.
    bool always(const extract::FileFacts& facts, std::uint32_t def);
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
    /// Whether a `#[path]` of a file beside it, or of one further up, names `file`.
    bool named_by_path(FileId file);
    enum class Mount : std::uint8_t { plain, path, either };
    using Need = std::pair<FileId, Mount>;

    struct Incoming {
        Mount mode;
        Need owner;
    };

    bool has_plain_mount(FileId file);
    void index_mounts();
    std::optional<FileId> at(std::string_view dir, std::string_view base);
    /// Those of a file's statements, `rows`; RustUse::conditional too.
    Uses read(const extract::FileFacts& facts, std::span<const std::uint32_t> rows);
    /// Whether the macros that are given what stands at byte `at`, if any, write it for each build.
    bool handed_on(const extract::FileFacts& facts, std::uint32_t at);

    RustFiles& files_;
    // Like the other caches, these belong to this immutable file snapshot.
    std::map<FileId, std::vector<Incoming>> incoming_;
    bool mounts_indexed_ = false;
    std::map<FileId, std::vector<FileId>> roots_;
    Declared parents_;
    std::map<FileId, Declared> declared_;                      // declared_in()
    std::map<std::pair<std::string, bool>, Declared> folders_; // declared_for()
    std::map<std::string, std::set<FileId>> by_path_;          // named_by_path(), by folder
    std::map<FileId, std::vector<std::uint32_t>> around_;      // modules_of()
    std::map<FileId, std::set<std::uint32_t>> writers_;        // writes_items()
    std::map<FileId, std::vector<std::uint32_t>> by_name_;     // called(): the rows, by name
    std::map<std::pair<RustItem, bool>, Uses> uses_;           // uses_in()
    std::map<FileId, std::vector<Block>> blocks_;              // blocks_of()
    std::map<FileId, Uses> crates_;                            // crates_called()
};

/// `mod till;`, whose items are in a file.
bool rust_out_of_line(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_TREE_HPP
