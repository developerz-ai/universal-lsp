// Name lookup for one file's references, in the order ADR 0010 fixes:
// local scope -> imported names -> same module -> enclosing namespaces ->
// globally unique name. A member access (`x.m()`) goes through receiver typing
// first (receivers.cpp). Another file's internal-linkage definition
// (Visibility::file) is never a target.
//
// More than one target is never a certain edge: it is a candidate set,
// capped at kCandidateCap; past the cap the reference is counted, not fanned
// out. Every name a lookup touches is recorded in `consulted`, which is what
// lets the reverse index re-resolve exactly the files a change can affect.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP

#include "analysis/resolve/project_config.hpp"
#include "file_set.hpp"
#include "keyword_args_fwd.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace {
    explicit Workspace(std::string root) : config(std::move(root)) {}

    StringPool strings;
    FileSet files;
    ProjectConfig config;
    std::vector<FileRecord> records;
    QualifiedNames names;
    ReverseNames reverse;
    std::uint64_t candidates_examined = 0;
    /// References resolved through a Tier 3 receiver type (cumulative).
    std::uint64_t typed_receivers = 0;
    /// (file << 32 | import) -> the targets of a re-export statement. Valid
    /// for one Resolver::resolve() batch: no facts or config change inside one.
    FlatMap<std::uint64_t, std::vector<FileId>> reexport_targets;

    /// A name looked up through re-exports from a set of files: every
    /// definition reached, and the re-export statements that named no file
    /// (one appearing later can change the answer).
    struct ExportWalk {
        std::vector<SymRef> defs;
        std::vector<std::uint64_t> missing; // file << 32 | import
    };

    /// (files, name) -> its walk, for the same batch.
    std::map<std::pair<std::vector<FileId>, Sid>, ExportWalk> export_walks;
};

/// A reference's Tier 3 receiver type (FileFacts `receiver_type`).
struct TypeHint {
    extract::TypeVia via = extract::TypeVia::none;
    std::string_view text;
};

struct Outcome {
    enum class Kind : std::uint8_t { none, resolved, candidates, parked, over_cap, external };

    Kind kind = Kind::none;
    graph::Provenance provenance = graph::Provenance::resolved;
    std::vector<SymRef> targets;
    std::uint32_t count = 0;

    static Outcome of(std::vector<SymRef> targets, graph::Provenance certain);

    bool found() const noexcept { return kind == Kind::resolved || kind == Kind::candidates; }

    bool certain() const noexcept { return kind == Kind::resolved; }
};

/// Declared in a class body (a C++ `virtual f() = 0;` is a function there).
bool in_class(const extract::FileFacts& facts, std::uint32_t def);

/// A kind that lives on an instance: reachable through a receiver, never as a
/// bare name.
bool member_kind(extract::DefKind kind) noexcept;

/// The files `tu`'s preprocessor puts in it: `tu` itself, plus every file
/// reachable along its `#include` edges, transitively (an included header's own
/// includes reach the includer too). Empty when the file is not live.
std::vector<FileId> include_closure(Workspace& ws, FileId tu);

/// Which definition kinds a reference context can land on.
bool accepts(extract::RefContext context, extract::DefKind kind) noexcept;

/// `facts`' re-export statements (spec and names), in order: a change to
/// them is a change to the file's export surface.
std::vector<std::string> reexports_of(const extract::FileFacts& facts);

/// Every name `facts` (the file `importer`) re-exports: the names a
/// `export { a } from` lists, every export of an `export * from` target
/// (transitively). A lookup of one of them through this file depends on its
/// re-export statements; the reverse index re-resolves those lookups by name.
void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out);

struct CppAliasIndex {
    std::map<std::pair<std::string, std::string>, std::vector<std::uint32_t>> aliases;
    std::map<std::string, std::uint32_t, std::less<>> namespaces;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> scopes;
    std::vector<std::uint32_t> owners;
};

class Lookup {
public:
    /// `consulted` and `stems` collect what the lookups depended on: names
    /// (ReverseNames) and import-spec stems of re-exports followed. `facts`:
    /// the file's full facts for resolve(); its surface (FactsSource) is
    /// enough for type_named and member_of_type, which read no reference.
    Lookup(Workspace& ws, FileId file, const extract::FileFacts& facts, FlatSet<Sid>& consulted,
           std::vector<std::string>& stems);

    Outcome resolve(std::uint32_t ref);

    /// The bare-name chain (no receiver) for `name` seen from `enclosing`.
    Outcome by_name(std::string_view name, extract::RefContext context, std::uint32_t enclosing);

    /// A type name resolved to exactly one class-like definition, or nullopt.
    std::optional<SymRef> type_named(std::string_view name, std::uint32_t enclosing,
                                     graph::Provenance& provenance);

private:
    bool cpp_namespace_function(SymRef ref) const;
    bool cpp_member_using(SymRef owner, std::string_view name,
                          const std::vector<SymRef>& found) const;
    std::string cpp_namespace_alias(std::string_view name, std::uint32_t at,
                                    unsigned depth = 0) const;
    Outcome cpp_using(Sid name, std::string_view text, extract::RefContext context,
                      std::uint32_t& scope_rank);
    Outcome cpp_included_directives(Sid name, extract::RefContext context);
    // lookup.cpp
    Outcome local(Sid name, extract::RefContext context, std::uint32_t enclosing,
                  std::uint32_t before = extract::kNone);
    Outcome imported(Sid name, std::string_view text, extract::RefContext context,
                     std::uint32_t enclosing);
    bool java_static_import_visible(SymRef member) const;
    std::vector<SymRef> java_static_members(std::span<const FileId> files, std::string_view type,
                                            std::string_view name, extract::RefContext context);
    Outcome same_module(Sid name, extract::RefContext context);
    Outcome nested(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    Outcome global(Sid name, extract::RefContext context, bool member, bool instance_only = false);

    // reexports.cpp
    /// `name` in the export tables of `files`, following re-exports
    /// (`export * from`, `export { name } from`) where a file has none.
    Outcome in_exports(std::span<const FileId> files, std::string_view name,
                       extract::RefContext context);
    void walk_exports(std::span<const FileId> files, Sid name, std::string_view text,
                      std::uint32_t depth, std::vector<FileId>& visited,
                      Workspace::ExportWalk& out);

    // Preserve the inheritance limit across a base type's named static imports.
    int member_depth_ = 0;

    // receivers.cpp
    /// `path`: the receiver is a qualifier (`T::m`), not a value.
    Outcome member(std::string_view receiver, bool path, std::string_view name,
                   extract::RefContext context, std::uint32_t enclosing, const TypeHint& hint,
                   bool alias_bound);
    /// `name` on a receiver Tier 3 typed: certain when the type resolves to
    /// exactly one class (or qualified owner) that has the member.
    Outcome typed(const TypeHint& hint, std::string_view name, extract::RefContext context,
                  std::uint32_t enclosing);
    Outcome csharp_alias_member(Sid receiver_sid, std::string_view receiver, std::string_view name,
                                extract::RefContext context, std::uint32_t enclosing);
    Outcome kotlin_qualified_member(std::string_view type, std::string_view member,
                                    extract::RefContext context, std::uint32_t enclosing);

    /// A type name as spelled in `file`, inside `enclosing`.
    struct TypeIn {
        std::string_view type;
        FileId file = 0;
        std::uint32_t enclosing = extract::kNone;
    };

    /// What `target` gives: a callee's declared type, a class's instance.
    std::optional<TypeIn> type_of(SymRef target);
    /// One hop of a member path (types::FileTypes::foreign_path).
    std::optional<TypeIn> step(const TypeIn& in, std::string_view member);
    Outcome member_of_type(std::string_view type, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);
    std::optional<SymRef> proven_base(std::uint32_t ref);
    std::vector<SymRef> member_of(SymRef owner, std::string_view name, extract::RefContext context,
                                  int depth, bool static_only = false);

    bool ordered_python_member(std::string_view language, std::size_t parent_count, SymRef base,
                               std::span<const SymRef> inherited) const {
        if (language == "python" && parent_count > 1) {
            // A later direct base can precede a grandparent in Python's C3 order.
            for (const auto member : inherited) {
                if (member.file != base.file ||
                    rec(member.file).surface().defs.parent[member.def] != base.def) {
                    return false;
                }
            }
        }
        return true;
    }

    /// nullopt means an unresolved base could supply the member.
    std::optional<std::vector<SymRef>> find_member(SymRef owner, std::string_view name,
                                                   extract::RefContext context, int depth,
                                                   bool static_only = false);
    std::vector<SymRef> direct_members(SymRef owner, std::string_view name,
                                       extract::RefContext context, bool static_only);
    void remove_shadowed_java_imports(std::span<const SymRef> named,
                                      std::vector<SymRef>& on_demand);
    bool same_java_parameters(SymRef derived, SymRef inherited);
    /// The class a `self`/`this` inside `enclosing` means: a class-like
    /// ancestor, or the owner named by a qualified method (`impl Foo`, Go
    /// receivers: `Foo::m`, `Foo.m`).
    std::optional<SymRef> owner_of(std::uint32_t enclosing);
    /// `receiver<sep>name` by qualified name, looked up as C++ and Ruby do:
    /// inside each class-like scope enclosing `enclosing`, innermost first,
    /// then at the top level (`cache::f` in `ulsp::cli` finds `ulsp::cache::f`).
    Outcome qualified(std::string_view receiver, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing, bool alias_bound = false);

    struct ValueBinding {
        std::optional<std::uint32_t> type_row;
        bool visible = false;
    };

    ValueBinding binding(Sid name, std::uint32_t enclosing) const;
    /// `o` without free functions where a value's member is never one
    /// (FileRecord::members_only).
    Outcome members(Outcome o) const;

    bool visible_from(std::uint32_t scope, std::uint32_t enclosing) const;

    Outcome imported_member(Sid receiver, std::string_view name, extract::RefContext context);

    /// Header-local C++ definitions are visible only through preceding includes.
    bool reachable(const NameEntry& e) const;

    Sid consult(std::string_view text);

    /// True when a `using namespace` directive of this file covers `ref`: the
    /// file writes exactly one directive, `ref` is a type reference, and `ref`
    /// sits after the directive inside its scope. Anything the extractor's own
    /// certification could not prove (a second directive, a preprocessor splice
    /// between them) keeps the conservative path.
    bool directive_covers(std::uint32_t ref) const;

    /// A read or write of `text` inside a function declaring a parameter of
    /// that name: a local binding, never a reference to anything indexed.
    bool parameter_bound(std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) const;

    friend std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref);

    const FileRecord& rec(FileId id) const { return ws_.records[id]; }

    Workspace& ws_;
    FileId file_;
    const FileRecord& self_;
    const extract::FileFacts& facts_;
    std::optional<std::uint32_t> reference_offset_;
    CppAliasIndex namespace_aliases_;
    FlatSet<Sid>& consulted_;
    std::vector<std::string>& stems_;
    /// Re-export statements (file << 32 | import) whose stems are in stems_.
    FlatSet<std::uint64_t> stemmed_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
