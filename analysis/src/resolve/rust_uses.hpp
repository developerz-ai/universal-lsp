// The `use` declarations of a Rust file, each tree read once into its paths, and
// the modules of a crate by where its files are.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/support/scoped_rows.hpp"
#include "analysis/support/strings.hpp"
#include "cargo_crates.hpp"
#include "file_set.hpp"

#include <cstdint>
#include <functional>
#include <map>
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
    /// Where in the text that name stands behind an `as`; kNone: there is none.
    std::uint32_t bound_at = extract::kNone;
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
    /// A macro is given it (FileFacts::given), and nothing else makes it conditional:
    /// RustPaths::conditional asks whether the macro does.
    bool given = false;
    /// `extern crate a as b;`: `a` is a crate, whatever module is called that.
    bool of_crate = false;
};

/// `type` of `r#type`: a name is what stands behind the escape, as rustc compares two and looks for
/// the file of a `mod r#type;`. Modules, and what RustPaths asks them for, go by such names.
std::string_view rust_unescaped(std::string_view name) noexcept;

/// `a::type` of `a::r#type`.
std::string rust_plain(std::string_view path);

/// The paths of one `use` as its text spells them; `places`, one for each: where each segment
/// stands in it. Pure.
std::vector<RustUse> read_rust_use(std::string_view tree,
                                   std::vector<std::vector<std::uint32_t>>* places = nullptr);

/// Those of import `row` of a file; of `extern crate a as b;` too, whose path begins as `::a` does,
/// or, where `a` is `self`, with `crate`.
std::vector<RustUse> read_rust_import(const extract::FileFacts& facts, std::uint32_t row,
                                      std::vector<std::vector<std::uint32_t>>* places = nullptr);

/// `std`, `core`: a crate that comes with the compiler, and that no manifest names.
bool rust_sysroot(std::string_view name) noexcept;

/// The uses of one file, with the names of their paths plain (rust_plain).
struct RustUses {
    RustUses(StringPool& strings, const extract::FileFacts& facts);

    std::vector<RustUse> all;
    /// Bound name -> rows of `all`, by where each is visible.
    ScopedRows<Sid> named;
    /// 0 -> the globs among `all`.
    ScopedRows<Sid> globs;
    /// Inline module (RustUse::space) -> rows of `all`: the globs among its items, in no block.
    std::map<std::string, std::vector<std::uint32_t>, std::less<>> item_globs;
    /// Some use is a restricted re-export: who sees it turns on who asks.
    bool restricted = false;
};

/// A module of a crate: a file's own (`inner` empty), or an inline one in it. Also
/// what a path goes through like a module: an enum. `inner` is a plain path (rust_plain).
struct RustSpace {
    FileId file = kNoFile;
    std::string inner;

    friend auto operator<=>(const RustSpace&, const RustSpace&) = default;
};

/// RustSpace::inner of definition `def` of a file; of the file's own module with kNone.
std::string rust_inner(const extract::FileFacts& facts, std::uint32_t def);

/// The crate roots `file` can belong to, and the directory their modules are in.
struct RustCrate {
    std::string dir;
    std::vector<FileId> roots;
};

/// A module as its crate has it: the crate roots that declare it, and its path
/// below them (`a::b` is {"a", "b"}). `roots` empty: no crate root is known to
/// declare its file, and `path` is below that file's own module.
struct RustModule {
    std::vector<FileId> roots;
    std::vector<std::string> path;
};

/// A `mod name;` whose file is not where the layout of `in` would have it: a `#[path]`
/// names it, or it is a module of such a file.
struct RustDeclared {
    RustSpace in;
    std::string name;
    bool by_path = false;
};

/// Whether a module is inside another: proven so, proven not, or not known.
enum class RustSees : std::uint8_t { no, yes, maybe };

/// Where a file's modules are, worked out once per file.
class RustLayout {
public:
    /// Whether the crate of `root` declares the module `path` (`tools`, `lib`) below it.
    using Declares = std::function<bool(FileId root, std::span<const std::string> path)>;
    /// What declares `file` where its place does not say so; empty for most files.
    using Elsewhere = std::function<std::span<const RustDeclared>(FileId file)>;

    RustLayout(const FileSet& files, CargoCrates& cargo, Declares declares, Elsewhere elsewhere)
        : files_(files), cargo_(cargo), declares_(std::move(declares)),
          elsewhere_(std::move(elsewhere)) {}

    void clear() {
        places_.clear();
        owned_.clear();
        modules_.clear();
    }

    const std::optional<RustCrate>& crate(FileId file) { return place(file).crate; }

    /// `file` is the root of its crate.
    bool is_root(FileId file) { return place(file).root; }

    /// The directory the files of the modules in `space` are in.
    std::string module_dir(const RustSpace& space);
    /// The file of module `name` declared in `space` (`mod name;`).
    std::optional<FileId> child(const RustSpace& space, std::string_view name);
    /// The one it has where a `#[path]` names the file of `space`: beside that file.
    std::optional<FileId> child_beside(const RustSpace& space, std::string_view name);
    /// `inner` is `outer` or a module inside it, in the same crate: it sees what
    /// is private there. Where the crate of either is not known, and they are not
    /// in one file, or they share only some of their crates, maybe.
    RustSees inside(const RustSpace& inner, const RustSpace& outer);
    /// The modules `space` is, one a path: more than one where a `#[path]` makes a file a
    /// module a second time. One without a root when no crate is known to declare it.
    std::vector<RustModule> modules_of(const RustSpace& space);
    /// The crate roots that declare `file`, by whichever path.
    std::vector<FileId> roots_of(FileId file);
    /// The edition `file` is built in; 0 when no manifest says.
    std::uint16_t edition(FileId file);
    /// `a` and `b` are of one crate, whose private items a path in it may name. Where
    /// the crate of either is not known, maybe, unless none can be both's.
    RustSees same_crate(FileId a, FileId b);
    /// `from` is inside the module `restriction` names from `in` (`super`,
    /// `crate::a`, `super::super::b`): its path is a prefix of `from`'s, in the
    /// same crate. Where either is not placed in a crate, but in the same file,
    /// the paths within that file decide; anywhere else it is not known.
    RustSees sees(const RustSpace& from, const RustSpace& in, std::string_view restriction);

    /// Which crate `file` is in turned on what a crate above declares
    /// (`mod tools { mod lib; }`): a change to one named lib or main can move it.
    bool asks_roots(FileId file) { return place(file).asks_roots; }

private:
    struct Place {
        std::optional<RustCrate> crate;
        bool root = false;
        bool asks_roots = false;
        std::string dir; // module_dir() of the file's own module
        /// No crate root declares it where it lies: a `#[path]` alone says what it is.
        bool moved = false;
        /// A `#[path]` names it, so its modules are beside it, there where it says so.
        bool by_path = false;
    };

    const Place& place(FileId file);
    /// Where `file` lies, whoever else declares it.
    Place lies(FileId file);
    /// The module `at` is of the crates whose roots declare it, `mod` by `mod`.
    RustModule laid_out(const Place& at);
    std::optional<FileId> child_in(std::string dir, std::string_view inner,
                                   std::string_view name) const;
    std::optional<RustCrate> crate_of(FileId file, bool& asked);
    /// The targets of its package `file` can be a module of: the nearest that declare
    /// it, else the nearest above it.
    std::optional<RustCrate> targets_of(FileId file);
    std::vector<FileId> roots_in(std::string_view dir, bool& asked);
    /// A lib.rs or main.rs that a crate above declares as a module: no root.
    bool owned(FileId file, bool& asked);

    const FileSet& files_;
    CargoCrates& cargo_;
    Declares declares_;
    Elsewhere elsewhere_;
    std::unordered_map<FileId, Place> places_; // what it hands out stays where it is
    /// Files whose place or modules are being worked out, each named by the one before it.
    int depth_ = 0;

    struct Owned {
        bool is = false;
        bool asked = false; // what a crate above declares was read
    };

    std::unordered_map<FileId, Owned> owned_;
    std::unordered_map<FileId, std::vector<RustModule>> modules_; // of each file's own
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_USES_HPP
