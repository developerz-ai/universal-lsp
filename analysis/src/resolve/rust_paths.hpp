// Where a Rust path leads: through modules, enums and re-exports, every segment
// resolved or the whole path unknown. What two readings of a path give is in doubt and never
// a certain answer. What an `#[cfg]` may leave out is certain where nothing else can be meant:
// a build without it compiles no path to it.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_PATHS_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "rust_uses.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

/// What a macro makes of the items a call gives it (FileFacts::given): writes each where the
/// call stands, always or under an `#[cfg]`; or that is not known.
enum class RustHands : std::uint8_t { unknown, conditional, on };

struct RustFound {
    /// Definitions; with def == kNone, the module a file is.
    std::vector<SymRef> refs;
    bool external = false; // some of it is another crate's
    bool doubt = false;    // not proven to be all, or to be the one
    bool absent = false;   // some builds leave it out: what is looked for next may be meant there
    /// Something that is not seen here may have the name: a crate's glob that was passed, a macro
    /// that may write the item. It is asked only of what may be `absent`.
    bool open = false;

    /// Both, and what either leaves open.
    void add(const RustFound& other);
    /// It was reached by way of `start`: as sure as that is.
    void follow(const RustFound& start);

    bool sure() const { return !doubt && !(absent && open); }
};

/// What a name is wanted as: a use of it, or (nullopt) something a path goes on
/// from, a module or a type.
using RustNeed = std::optional<extract::RefContext>;

/// What an answer depends on: the names asked for, rust_uses_of() of each file whose
/// `use`s were read, and the stems of the module files looked for.
struct RustTrace {
    FlatSet<Sid> names;
    FlatSet<Sid> stems;

    void add(const RustTrace& other);
};

/// What a lookup that reads the `use`s of the file at `path` consults, whatever the
/// name: a change to one can give any name.
std::string rust_uses_of(std::string_view path);
/// The same of the `extern crate`s of a crate's root, which may name one in all of its files.
std::string rust_crates_of(std::string_view path);

/// `inner::name`, or `name` in a file's own module: a plain path (rust_plain).
std::string rust_joined(std::string_view inner, std::string_view name);

/// Answers for one state of the workspace: clear() when a file or its facts change.
class RustPaths {
public:
    explicit RustPaths(Workspace& ws);
    RustPaths(const RustPaths&) = delete; // the layout asks this one
    RustPaths& operator=(const RustPaths&) = delete;

    void clear();
    const RustUses& uses(FileId file);

    /// The facts of `file` have a module of the file itself whose `#[path]` is told, or
    /// have none any more. Kept by clear().
    void moves(FileId file, bool some);

    /// What `name` is among the items of `in`, as `from` sees them.
    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   RustTrace& trace);
    /// The same beside another answer that a build may leave out: `open` too where something in
    /// `in` that is not seen here may have the name.
    RustFound one_of(const RustSpace& in, std::string_view name, RustNeed need,
                     const RustSpace& from, RustTrace& trace);
    /// That of all of `modules`, any of which a path may mean; `others`: and more than one thing.
    RustFound in_each(std::span<const SymRef> modules, bool others, std::string_view name,
                      RustNeed need, const RustSpace& from, RustTrace& trace);
    /// What `path`, in `from`, leads to. `binds`: the name a `use` binds by the whole
    /// path, which is not its start (`use log;`); empty for any other path.
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   std::string_view binds, RustTrace& trace);
    /// What `rest` leads to from `start`, as `from` sees it.
    RustFound walk(RustFound start, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from, RustTrace& trace);
    /// `name` through the glob `use` of `file`.
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need,
                      RustTrace& trace);
    /// What a bare `name!(..)` at byte `at` of `file` is by the text above it: a
    /// `macro_rules!` of the file, or of the ones above the `mod` that declares it.
    RustFound textual(FileId file, std::string_view name, std::uint32_t at, RustTrace& trace);
    /// What a `#[macro_use] extern crate` of the crate of `file` may give: in doubt, no
    /// fact says the attribute is there.
    RustFound macros_of_crates(FileId file, std::string_view name, RustTrace& trace);
    /// What the name `use`, of `from`, binds leads to.
    RustFound used(const RustSpace& from, const RustUse& use, RustNeed need, RustTrace& trace);
    /// The root of crate `name`, as the code of `from` names crates: an `extern crate` of its
    /// crate's root, its package's library, a dependency. `external`: one that is not here.
    RustFound crate_named(const RustSpace& from, std::string_view name, RustTrace& trace);
    /// `start`, what `name` is in `from`, and what a path from there may start at where a build
    /// leaves that out: a crate of the manifest, `std` and its like, or any where no manifest says.
    RustFound or_crate(RustFound start, const RustSpace& from, std::string_view name,
                       RustTrace& trace);
    /// `name` in what `modules` are, by a glob of `from`.
    RustFound shown(RustFound modules, const RustSpace& from, std::string_view name, RustNeed need,
                    RustTrace& trace);
    /// The files `use` goes through: the last module it names. `start`: what its first name is,
    /// where that is not the module's to say.
    RustFound files(FileId file, const RustUse& use, const std::optional<RustFound>& start,
                    RustTrace& trace);

    /// Which edition the code of `file` is in; 0: no manifest says.
    std::uint16_t edition(FileId file) { return layout_.edition(file); }

    /// What becomes of the items of `call`, a row of FileFacts::given of `file`, where that
    /// is one of another's items after both macros.
    RustHands hands(FileId file, std::uint32_t call, RustTrace& trace);
    /// `mod name` stands in `in`.
    bool declares(const RustSpace& in, std::string_view name) const;

    /// Whether which crate `file` is in turned on a `mod` of a crate above it.
    bool asks_roots(FileId file) { return layout_.asks_roots(file); }

    /// Whether code in `from` may see `item`, private to its module (or, `internal`, to its
    /// crate): true where that is not known.
    bool sees_private(const RustSpace& from, SymRef item, bool internal);

    /// A file lies where module `name` of `in` would, and no `mod name` is there: by
    /// its bare name it may be a crate that is meant.
    bool undeclared(const RustSpace& in, std::string_view name);

private:
    class Query;
    /// Space, name, need, whether the one asking is inside the space (a RustSees of
    /// RustLayout::inside: it sees what is private there) and in its crate (same_crate),
    /// through a glob, and the module asking where the space's file has a restricted
    /// re-export (who sees one turns on it).
    using Key = std::tuple<RustSpace, Sid, int, int, int, bool, RustSpace>;

    struct Answer {
        RustFound found;
        RustTrace trace;
    };

    template <class Ask>
    auto asked(RustTrace& trace, const Ask& ask);
    /// The row of `mod name` in `in`.
    std::optional<std::uint32_t> module_row(const RustSpace& in, std::string_view name) const;
    /// The files of `mod name;` in `in`: the one its layout has, or its `#[path]` names;
    /// more than one when `#[cfg]`s keep several. None where a `#[path]` on an inline
    /// module `in` is in moves them all, or is not told.
    std::vector<FileId> module_files(const RustSpace& in, std::string_view name);

    /// One of them, and the row of the `mod` that names it: again for each that does. kNone:
    /// it lies there, and there is no `mod`.
    struct ModuleFile {
        FileId file = kNoFile;
        std::uint32_t row = extract::kNone;
    };

    std::vector<ModuleFile> module_rows(const RustSpace& in, std::string_view name);
    /// Where the `#[path]` of the module at `row` of `in` leads, there or not.
    std::optional<std::string> path_of(const RustSpace& in, std::uint32_t row);
    /// RustLayout::Elsewhere: worked out once for all files of the workspace.
    std::span<const RustDeclared> elsewhere(FileId file);
    using Elsewhere = std::map<FileId, std::vector<RustDeclared>>;
    /// Notes in `out` the files of the `mod`s of `top`, one not where the layout has it, and
    /// of the files those name.
    void note_below(FileId top, std::string top_dir, Elsewhere& out);
    /// The modules a walk down one path has asked, each with how much of the path is left
    /// below it. An `#[cfg]` may keep `mod a {}` and `mod a;` both, and what is in the one
    /// and in the file of the other are often the same modules: twice the ways a level.
    using Passed = std::set<std::pair<RustSpace, std::size_t>>;

    /// `space` declares the module file at `path` below it, `mod` by `mod`, on some
    /// branch an `#[cfg]` may pick.
    bool declares_file(const RustSpace& space, std::span<const std::string> path, Passed& refused);
    /// The modules at `path` below `space`, `mod` by `mod`: inline, or the file of
    /// `mod a;`; on every branch an `#[cfg]` may pick, each once.
    std::vector<RustSpace> modules_at(const RustSpace& space, std::span<const std::string> path);
    void modules_at(const RustSpace& space, std::span<const std::string> path, Passed& passed,
                    std::vector<RustSpace>& out);

    Workspace& ws_;
    RustLayout layout_;
    FlatSet<FileId> movers_; // moves()
    std::optional<Elsewhere> elsewhere_;
    FlatMap<FileId, std::shared_ptr<const RustUses>> uses_;
    std::map<Key, Answer> answers_;
    /// hands(), the call alone: worked out once, as the next ones are, with what was read.
    std::map<std::pair<FileId, std::uint32_t>, std::pair<RustHands, RustTrace>> hands_;

    /// The macro calls among the items of a module, as rows of FileRecord::rust_item_calls and of
    /// FileFacts::given.
    struct ItemCalls {
        std::vector<std::size_t> written;
        std::vector<std::uint32_t> given;
    };

    const ItemCalls& item_calls(const RustSpace& in);
    std::map<FileId, std::map<std::string, ItemCalls>> item_calls_; // by module
    /// Query::writes_items() and unseen_items() of a module.
    std::map<RustSpace, std::pair<bool, RustTrace>> writers_;
    std::map<RustSpace, std::pair<bool, RustTrace>> unseen_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_PATHS_HPP
