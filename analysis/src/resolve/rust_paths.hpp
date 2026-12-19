// Where a Rust path leads: through modules, enums and re-exports, every segment
// resolved or the whole path unknown. What two readings of a path give, or an
// `#[cfg]` decides, is in doubt and never a certain answer.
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
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

struct RustFound {
    /// Definitions; with def == kNone, the module a file is.
    std::vector<SymRef> refs;
    bool external = false; // some of it is another crate's
    bool doubt = false;    // not proven to be all, or to be the one

    void add(const RustFound& other);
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

/// `inner::name`, or `name` in a file's own module.
std::string rust_joined(std::string_view inner, std::string_view name);

/// Answers for one state of the workspace: clear() when a file or its facts change.
class RustPaths {
public:
    explicit RustPaths(Workspace& ws);
    RustPaths(const RustPaths&) = delete; // the layout asks this one
    RustPaths& operator=(const RustPaths&) = delete;

    void clear();
    const RustUses& uses(FileId file);

    /// What `name` is among the items of `in`, as `from` sees them.
    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   RustTrace& trace);
    /// What `path`, in `from`, leads to. `binds`: the name a `use` binds by the whole
    /// path, which is not its start (`use log;`); empty for any other path.
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   std::string_view binds, RustTrace& trace);
    /// What `rest` leads to from `at`, as `from` sees it.
    RustFound walk(std::vector<SymRef> at, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from, RustTrace& trace);
    /// `name` through the glob `use` of `file`.
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need,
                      RustTrace& trace);
    /// The files `use` goes through: the last module it names.
    RustFound files(FileId file, const RustUse& use, RustTrace& trace);
    /// `mod name` stands in `in`.
    bool declares(const RustSpace& in, std::string_view name) const;

    /// Whether which crate `file` is in turned on a `mod` of a crate above it.
    bool asks_roots(FileId file) { return layout_.asks_roots(file); }

    /// A file lies where module `name` of `in` would, and no `mod name` is there: by
    /// its bare name it may be a crate that is meant.
    bool undeclared(const RustSpace& in, std::string_view name);

private:
    class Query;
    /// Space, name, need, whether the one asking is inside the space (a RustSees of
    /// RustLayout::inside: it sees what is private there), through a glob, and the module asking
    /// where the space's file has a restricted re-export (who sees one turns on it).
    using Key = std::tuple<RustSpace, Sid, int, int, bool, RustSpace>;

    struct Answer {
        RustFound found;
        RustTrace trace;
    };

    template <class Ask>
    RustFound asked(RustTrace& trace, const Ask& ask);
    /// The row of `mod name` in `in`.
    std::optional<std::uint32_t> module_row(const RustSpace& in, std::string_view name) const;
    /// The file of `mod name;` in `in`, where its layout tells it: none when a
    /// `#[path]` on it, or on an inline module `in` is in, puts it elsewhere.
    std::optional<FileId> module_file(const RustSpace& in, std::string_view name);
    /// `space` declares the module file at `path` below it, `mod` by `mod`, on some
    /// branch an `#[cfg]` may pick.
    bool declares_file(const RustSpace& space, std::span<const std::string> path);
    /// The modules at `path` below `space`, `mod` by `mod`: inline, or the file of
    /// `mod a;`; on every branch an `#[cfg]` may pick.
    std::vector<RustSpace> modules_at(const RustSpace& space, std::span<const std::string> path);

    Workspace& ws_;
    RustLayout layout_;
    FlatMap<FileId, std::shared_ptr<const RustUses>> uses_;
    std::map<Key, Answer> answers_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_PATHS_HPP
