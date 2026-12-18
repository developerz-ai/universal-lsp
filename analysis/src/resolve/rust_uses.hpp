// The `use` declarations of a Rust file, each tree read once into its paths, and
// the modules of a crate by where its files are.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/support/scoped_rows.hpp"
#include "analysis/support/strings.hpp"
#include "file_set.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::resolve {

/// One path of `use a::{b, c::D as E, f::*};`.
struct RustUse {
    /// Every segment, `self` in braces left out; "" first for a leading `::`.
    /// Without the `*` of a glob.
    std::vector<std::string> path;
    /// The name it binds; empty for a glob and for `as _`.
    std::string bound;
    bool glob = false;

    // Where it stands, for one of a file:
    std::uint32_t row = 0; // in FileFacts::imports
    /// The inline module it is in (`a::tests`), empty for the file's own.
    std::string space;
    /// In a block, not among the module's items: that block's own.
    bool in_block = false;
    bool reexport = false;
    /// `pub(super) use`, `pub(in crate::a) use`: the module it is shown in, as
    /// written (FileFacts::Imports::restriction); empty for any other.
    std::string restriction = {};
    /// Under an `#[cfg]`: some builds leave it out, and what it hides is meant.
    bool conditional = false;
};

/// The paths of one `use` as its text spells them. Pure.
std::vector<RustUse> read_rust_use(std::string_view tree);

/// The uses of one file.
struct RustUses {
    RustUses(StringPool& strings, const extract::FileFacts& facts);

    std::vector<RustUse> all;
    /// Bound name -> rows of `all`, by where each is visible.
    ScopedRows<Sid> named;
    /// 0 -> the globs among `all`.
    ScopedRows<Sid> globs;
};

/// A module of a crate: a file's own (`inner` empty), or an inline one in it. Also
/// what a path goes through like a module: an enum.
struct RustSpace {
    FileId file = kNoFile;
    std::string inner;

    friend auto operator<=>(const RustSpace&, const RustSpace&) = default;
};

/// The crate roots `file` can belong to, and the directory their modules are in.
struct RustCrate {
    std::string dir;
    std::vector<FileId> roots;
};

/// Where a file's modules are, worked out once per file.
class RustLayout {
public:
    /// Whether the crate of `root` declares the module `path` (`tools`, `lib`) below it.
    using Declares = std::function<bool(FileId root, std::span<const std::string> path)>;

    RustLayout(const FileSet& files, Declares declares)
        : files_(files), declares_(std::move(declares)) {}

    void clear() {
        places_.clear();
        owned_.clear();
    }

    const std::optional<RustCrate>& crate(FileId file) { return place(file).crate; }

    /// `file` is the root of its crate.
    bool is_root(FileId file) { return place(file).root; }

    /// The directory the files of the modules in `space` are in.
    std::string module_dir(const RustSpace& space);
    /// The file of module `name` declared in `space` (`mod name;`).
    std::optional<FileId> child(const RustSpace& space, std::string_view name);
    /// `inner` is `outer` or a module inside it: it sees what is private there.
    bool inside(const RustSpace& inner, const RustSpace& outer);
    /// How many modules up from `outer` the nearest one that holds `inner` is: 0
    /// when inside(inner, outer), kFar when no module of its crate does.
    int distance(const RustSpace& inner, const RustSpace& outer);
    /// How many modules up from `space` the module `restriction` names is (`super`
    /// 1, `crate::a` from `crate::a::b` 1); 0 when it names none above it.
    int reach(const RustSpace& space, std::string_view restriction);

    static constexpr int kFar = std::numeric_limits<int>::max();

    /// Which crate `file` is in turned on what a crate above declares
    /// (`mod tools { mod lib; }`): a change to one named lib or main can move it.
    bool asks_roots(FileId file) { return place(file).asks_roots; }

private:
    struct Place {
        std::optional<RustCrate> crate;
        bool root = false;
        bool asks_roots = false;
        std::string dir; // module_dir() of the file's own module
    };

    const Place& place(FileId file);
    std::optional<RustCrate> crate_of(FileId file, bool& asked);
    std::vector<FileId> roots_in(std::string_view dir, bool& asked);
    /// A lib.rs or main.rs that a crate above declares as a module: no root.
    bool owned(FileId file, bool& asked);

    const FileSet& files_;
    Declares declares_;
    std::unordered_map<FileId, Place> places_; // what it hands out stays where it is

    struct Owned {
        bool is = false;
        bool asked = false; // what a crate above declares was read
    };

    std::unordered_map<FileId, Owned> owned_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP
