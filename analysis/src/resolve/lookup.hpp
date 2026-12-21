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
#include "cpp_names.hpp"
#include "file_set.hpp"
#include "keyword_args_fwd.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"
#include "rust_macro_blocks.hpp"
#include "rust_paths.hpp"
#include "workspace.hpp"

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

    /// A certain target becomes the one candidate: the evidence is incomplete.
    void demote();
};

/// Declared in a class body (a C++ `virtual f() = 0;` is a function there).
bool in_class(const extract::FileFacts& facts, std::uint32_t def);

/// Declared directly in a C++ namespace body.
bool in_namespace(const extract::FileFacts& facts, std::uint32_t def);

/// A method or a field: reached through a receiver or an implicit one.
bool member_kind(extract::DefKind kind) noexcept;

/// Which definition kinds a reference context can land on.
bool accepts(extract::RefContext context, extract::DefKind kind) noexcept;

/// `facts`' re-export statements (spec and names), in order: a change to
/// them is a change to the file's export surface.
std::vector<std::string> reexports_of(StringPool& strings, const extract::FileFacts& facts);

/// Every name `facts` (the file `importer`) re-exports: the names a
/// `export { a } from` lists, every export of an `export * from` target
/// (transitively). A lookup of one of them through this file depends on its
/// re-export statements; the reverse index re-resolves those lookups by name.
void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out);

class CppLookup;

class Lookup {
public:
    /// `consulted` and `stems` collect what the lookups depended on: names
    /// (ReverseNames) and import-spec stems of re-exports followed. `facts`:
    /// the file's full facts for resolve(); its surface (FactsSource) is
    /// enough for type_named and member_of_type, which read no reference.
    Lookup(Workspace& ws, FileId file, const extract::FileFacts& facts, FlatSet<Sid>& consulted,
           std::vector<std::string>& stems);
    Lookup(const Lookup&) = delete;
    Lookup& operator=(const Lookup&) = delete;
    Lookup(Lookup&&) = delete;
    Lookup& operator=(Lookup&&) = delete;
    ~Lookup();

    Outcome resolve(std::uint32_t ref);

    /// The bare-name chain (no receiver) for `name` seen from `enclosing`.
    Outcome by_name(std::string_view name, extract::RefContext context, std::uint32_t enclosing);

    /// What serves a route: a controller and its method (or itself), from `enclosing`.
    Outcome action(std::string_view controller, std::string_view action, std::uint32_t enclosing);

    /// `alias S.Repo` after `alias Shop, as: S`: the files of `Shop.Repo`, set
    /// in `imports`, this file's (imports_elixir.cpp).
    void elixir_imports(std::vector<ImportResolution>& imports);

    /// The files each `use` of this Rust file goes through, set in `imports`, this
    /// file's (rust_names.cpp).
    void rust_imports(std::vector<ImportResolution>& imports);

    /// A type name resolved to exactly one class-like definition, or nullopt.
    std::optional<SymRef> type_named(std::string_view name, std::uint32_t enclosing,
                                     graph::Provenance& provenance);

private:
    /// Whether a name can mean a definition.
    enum class Reach : std::uint8_t { no, maybe, yes };

    // lookup.cpp
    Outcome resolve_reference(std::uint32_t ref);
    /// by_name() for every language but C++, whose scopes are its own
    /// (cpp_lookup.hpp); there, what the name alone suggests.
    Outcome chain(std::string_view name, extract::RefContext context, std::uint32_t enclosing);
    /// `call`: the reference row of an unqualified call, else kNone.
    // cpp_answers.cpp
    /// No file here defines, imports by using or hides `name` (`push_back`,
    /// `EXPECT_EQ`): no C++ scope can have it.
    bool cpp_unheard(Sid name) const;
    bool cpp_plain(std::uint32_t function);
    bool cpp_undeclared_in(std::uint32_t function, Sid name) const;
    /// A name, the function around the use, and what it is used as.
    /// and the arguments a call passes (kAnyArity: unknown).
    using CppQuestion = std::tuple<Sid, std::uint32_t, extract::RefContext, std::uint8_t>;
    Outcome cpp_bare(std::string_view text, extract::RefContext context, std::uint32_t enclosing,
                     std::uint32_t call);
    Outcome cpp_find_bare(std::string_view text, extract::RefContext context,
                          std::uint32_t enclosing, std::uint32_t call);
    CppLookup& cpp();
    // cpp_overloads.cpp
    /// The C++ call being resolved can mean `target`, by the number of its
    /// arguments; true when either count is unknown or `target` is no function.
    bool takes_arguments(SymRef target);
    /// `targets` without the overloads that cannot take the call, unless none can.
    void keep_viable(std::vector<SymRef>& targets);
    // cpp_entities.cpp
    /// One target for each C/C++ function. True when a C file's includes show a
    /// declaration: `targets` is then what they show, for certain.
    bool cpp_entities(std::vector<SymRef>& targets);
    // cpp_overloads.cpp
    /// A base of `cls` this file does not prove, under whose name some class
    /// has a member `name`: a bare `name` in `cls` may be that one.
    bool base_may_have(SymRef cls, Sid name, int depth = 0);
    /// `void ns::f() {}`: tagged a method, its owner a namespace.
    bool namespace_function(SymRef ref) const;
    Outcome local(Sid name, extract::RefContext context, std::uint32_t enclosing);
    Outcome imported(Sid name, std::string_view text, extract::RefContext context,
                     std::uint32_t enclosing);
    bool java_static_import_visible(SymRef member) const;
    /// variable_receivers.cpp, Java and Kotlin: a variable named `text` may be in scope at
    /// `enclosing` beside this file's own bindings (an inherited field, a Java static
    /// import): the name is read as it, never as a class of that name.
    bool variable_named(std::string_view text, std::uint32_t enclosing);
    std::vector<SymRef> java_static_members(std::span<const FileId> files, std::string_view type,
                                            std::string_view name, extract::RefContext context);
    Outcome same_module(Sid name, extract::RefContext context);
    // imports_swift.cpp
    Outcome swift_module(Sid name, extract::RefContext context);
    /// Of definitions in several modules, those of this file's own, else of
    /// the ones it imports; false when this file sees none of them.
    bool prefer_swift_module(std::vector<SymRef>& refs) const;
    /// An import of this file shows `ref`.
    bool swift_imports(SymRef ref) const;
    /// Whether this file may name `ref`, by its access level.
    Reach swift_sees(SymRef ref) const;
    /// `o` without what this file may not name; a candidate where it is not sure.
    void limit_to_seen(Outcome& o) const;
    Outcome nested(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    Outcome global(Sid name, extract::RefContext context, bool member, bool instance_only = false,
                   std::uint32_t enclosing = extract::kNone);
    // ruby_constants.cpp: `found` in `owner`, and where an ancestor of it may not be there
    // (`include M if x`), what the lookup finds past the class too, neither certain.
    Outcome ruby_maybe_past(SymRef owner, std::string_view text, extract::RefContext context,
                            std::uint32_t enclosing, std::vector<SymRef> found);
    // `path::name` through the ancestors of the class around it.
    Outcome ruby_inherited_path(std::string_view path, std::string_view name,
                                extract::RefContext context, std::uint32_t enclosing);
    // ruby_methods.cpp
    /// find_member() for Ruby: one ancestor reached twice is asked once.
    std::optional<std::vector<SymRef>> ruby_member(SymRef owner, std::string_view name,
                                                   extract::RefContext context, int depth);
    /// Adds what has a name and includes `module`; false when something without
    /// one does, or too much does.
    bool ruby_includers(SymRef module, std::vector<SymRef>& includers);

    /// What a bare Ruby call can mean, and what each module asked so far said.
    struct RubySelf {
        std::vector<SymRef> found;
        FlatMap<std::uint64_t, bool> seen; // file << 32 | def
        bool doubt = false;                // ruby_doubts_ has one of them
    };

    /// Adds what `name` is on an `owner`, and on everything that includes it;
    /// true when each of those has one and all are known.
    bool ruby_on_self(SymRef owner, std::string_view name, extract::RefContext context, int depth,
                      RubySelf& self);
    Outcome ruby_self_call(SymRef owner, std::string_view name, extract::RefContext context,
                           bool on_class = false); // in a `def self.f`
    void ruby_class_call(std::string_view receiver, Outcome& o) const;
    /// `cls` or a superclass may have a `new` from `extend M` (facts.scm).
    bool ruby_extended(SymRef cls, int depth = 0);
    // imports_elixir.cpp
    /// `text` is how Elixir spells a module.
    bool elixir_module_name(std::string_view text) const;
    /// The whole name `text` stands for, through aliases and nesting.
    std::string elixir_module(std::string_view text, std::uint32_t enclosing);
    Outcome elixir_named(const std::string& qualified, extract::RefContext context);
    Reach unseen(const NameEntry& e, std::uint32_t enclosing) const;

    // reexports.cpp
    /// `name` in the export tables of `files`, following re-exports
    /// (`export * from`, `export { name } from`) where a file has none.
    Outcome in_exports(std::span<const FileId> files, std::string_view name,
                       extract::RefContext context);
    void walk_exports(std::span<const FileId> files, Sid name, std::string_view text,
                      std::uint32_t depth, std::vector<std::pair<FileId, Sid>>& visited,
                      Workspace::ExportWalk& out);
    /// This file's answer depends on the files a statement (file << 32 | import)
    /// of another names.
    void follow(std::uint64_t statement);

    FlatMap<CppQuestion, Outcome> cpp_answers_;
    FlatMap<std::uint32_t, bool> cpp_plain_;
    using RubyQuestion = std::tuple<Sid, FileId, std::uint32_t, extract::RefContext>;
    FlatMap<RubyQuestion, std::optional<std::vector<SymRef>>> ruby_members_;
    /// Those whose answer a module that is not here may stand before.
    std::set<RubyQuestion> ruby_doubts_;
    std::set<RubyQuestion> ruby_open_;           // the answer is a guarded base's only: may be none
    StringMap<std::vector<SymRef>> ruby_top_;    // past a guarded base: what a name finds
    FlatMap<std::uint32_t, bool> ruby_unpinned_; // a class of this file -> a base may hold any name

    // Preserve the inheritance limit across a base type's named static imports.
    int member_depth_ = 0;

    // receivers.cpp
    /// `path`: the receiver is a qualifier (`T::m`), not a value.
    Outcome member(std::string_view receiver, bool path, std::string_view name,
                   extract::RefContext context, std::uint32_t enclosing, const TypeHint& hint);
    /// `name` on a receiver Tier 3 typed: certain when the type resolves to
    /// exactly one class (or qualified owner) that has the member.
    Outcome typed(const TypeHint& hint, std::string_view name, extract::RefContext context,
                  std::uint32_t enclosing);
    Outcome csharp_alias_member(Sid receiver_sid, std::string_view receiver, std::string_view name,
                                extract::RefContext context, std::uint32_t enclosing);
    /// `receiver::name` in C++.
    Outcome cpp_path(std::string_view receiver, std::string_view name, extract::RefContext context,
                     std::uint32_t enclosing);
    /// `Outer.Inner` whose first name this file resolves: `member` of the nested type
    /// (parked when the path or the member is not there); none when `Outer` is unresolved.
    Outcome nested_type_member(std::string_view type, std::string_view member,
                               extract::RefContext context, std::uint32_t enclosing);
    Outcome kotlin_qualified_member(std::string_view type, std::string_view member,
                                    extract::RefContext context, std::uint32_t enclosing);
    /// Kotlin: whether an extension `name` may be what `x.name()` on a `type` calls; `out`, when
    /// given, gets them (a cap and one past it).
    bool kotlin_extensions(std::string_view type, std::uint32_t enclosing, std::string_view name,
                           std::vector<SymRef>* out);
    /// The extensions `name` written on exactly `owner` (their receiver proven where
    /// each is written); a Kotlin class's member table holds them beside its members.
    /// nullopt: more of that receiver's name than one reference may look through.
    std::optional<std::vector<SymRef>> receiver_members(SymRef owner, std::string_view name,
                                                        extract::RefContext context);
    /// The class extension `def` of this file is written on (Defs::receiver), proven.
    std::optional<SymRef> extension_receiver(std::uint32_t def);
    /// C#: `members`, what `x.name` reaches on `cls` (x's class, proven as `certain`
    /// says), with the extension methods x may take instead. Certain: the one written on
    /// cls or a base, its namespace in scope here. One in scope beside a member: both.
    Outcome csharp_extensions(Outcome members, SymRef cls, graph::Provenance certain,
                              std::string_view name, extract::RefContext context,
                              std::uint32_t enclosing);
    enum class InScope : std::uint8_t { no, maybe, yes };
    /// C#: extension `e` may be called at `enclosing`: accessible there, its namespace
    /// around it, under a using, or under a global using of every project that compiles
    /// this file (yes), or of a project that may (maybe; csharp_projects.hpp); and its
    /// assembly seen by this file's compilation (csharp_sees).
    InScope csharp_in_scope(SymRef e, std::uint32_t enclosing);
    /// Namespace `space` in scope at `enclosing`; the global-using part cached per batch.
    Tri csharp_named(std::string_view space, std::uint32_t enclosing);
    /// What `e`'s file declares is seen here: CSharpProjects::visible, cached per batch.
    Tri csharp_sees(SymRef e);
    /// Kotlin: a certain top-level extension no import or package shows to this file
    /// (found through its receiver's member table) becomes a candidate.
    void kotlin_unseen_extension(Outcome& o);
    /// The bindings of `name` in the scopes around `enclosing`.
    std::vector<std::uint32_t> bindings_around(Sid name, std::uint32_t enclosing) const;

    /// A type name as spelled in `file`, inside `enclosing`.
    struct TypeIn {
        std::string_view type;
        FileId file = 0;
        std::uint32_t enclosing = extract::kNone;
        /// Byte offset it is read at; kNone: where `enclosing` starts.
        std::uint32_t at = extract::kNone;
        /// The class itself: its static members, not an instance's.
        bool itself = false;
    };

    /// What `target` gives: a callee's declared type, a class's instance.
    std::optional<TypeIn> type_of(SymRef target);
    /// One hop of a member path (types::FileTypes::foreign_path).
    std::optional<TypeIn> step(const TypeIn& in, std::string_view member);
    /// Every hop of `path` from `at` (its type up to the first space).
    std::optional<TypeIn> walk(TypeIn at, std::string_view path);
    Outcome member_of_type(std::string_view type, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);
    /// A C typedef as the struct it names: the one it defines (`typedef
    /// struct S { ... } T;`), or the one its definition column holds (`typedef
    /// struct S *T;`); itself otherwise (an anonymous struct's fields are its).
    std::optional<SymRef> c_typedef_target(SymRef type, graph::Provenance& provenance);
    std::optional<SymRef> proven_base(std::uint32_t ref);
    std::optional<SymRef> named_base(std::uint32_t ref);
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
    /// Whether a bare name inside `enclosing` reaches the members of `cls`, a
    /// class-like def of this file: only through the language's implicit
    /// receiver (`receivers.implicit_self`), and in Ruby only in the innermost
    /// class. TypeScript's `name` in a method is never its class's `name`.
    bool bare_reaches_members(std::uint32_t cls, std::uint32_t enclosing);
    /// `receiver<sep>name` by qualified name, looked up as C++ and Ruby do:
    /// inside each class-like scope enclosing `enclosing`, innermost first,
    /// then at the top level (`cache::f` in `ulsp::cli` finds `ulsp::cache::f`).
    /// PHP `Shop\Store`: a namespace (`Shop\Store::f`), else the class `Store`
    /// of `Shop` (`Shop::Store::m`).
    Outcome qualified(std::string_view receiver, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing);
    Outcome qualified_path(std::string_view receiver, std::string_view name,
                           extract::RefContext context, std::uint32_t enclosing);

    /// `o` without free functions where a value's member is never one
    /// (FileRecord::members_only).
    Outcome members(Outcome o) const;

    bool visible_from(std::uint32_t scope, std::uint32_t enclosing) const;

    Outcome imported_member(Sid receiver, std::string_view name, extract::RefContext context,
                            std::uint32_t enclosing);
    /// `o`, found by its qualified name alone, is another file's in a language where a
    /// file sees only what it imports.
    bool unimported(const Outcome& o) const;
    /// Member `name` of `item`, which import `row` takes from its module.
    Outcome item_member(std::uint32_t row, std::string_view item, std::string_view name,
                        extract::RefContext context);
    /// The imports binding `name` that `enclosing` sees: those of the innermost
    /// scope that has one, kept in `held`.
    std::span<const std::uint32_t> imports_in_view(Sid name, std::uint32_t enclosing,
                                                   std::vector<std::uint32_t>& held) const;
    /// Where a lookup from `enclosing` is made: at_, unless that is elsewhere.
    std::uint32_t place(std::uint32_t enclosing) const;
    // cpp_receivers.cpp, cpp_bases.cpp
    struct CppValue;
    /// Member `name` of what `expression` (extract/cpp_types.hpp) gives; kind
    /// `none` when its class is not proven.
    Outcome cpp_typed(std::string_view expression, std::string_view name,
                      extract::RefContext context, std::uint32_t enclosing);
    std::optional<CppValue> cpp_base(std::string_view base, std::uint32_t enclosing);
    std::optional<CppValue> cpp_step(const CppValue& on, std::string_view step);
    /// What one lookup of one name has had of each (class, depth) it asked: a
    /// base every branch reaches is asked once, not once a branch.
    template <class T>
    using CppAsked = std::map<std::tuple<FileId, std::uint32_t, int>, T>;
    std::optional<CppValue> cpp_field(SymRef cls, std::string_view name);
    std::optional<CppValue> cpp_field(SymRef cls, std::string_view name, int depth,
                                      CppAsked<std::optional<CppValue>>& asked);
    std::optional<CppValue> cpp_value_of(std::span<const SymRef> targets, bool call);
    std::vector<SymRef> cpp_members(SymRef cls, std::string_view name, extract::RefContext context,
                                    bool& doubt);
    /// `name` in `cls` is a field, or a `using` takes it from another class than
    /// the one `found` is in.
    bool cpp_field_called(SymRef cls, std::string_view name, std::span<const SymRef> found);
    /// The members `name` of `cls` or of every base that has some; nullopt when
    /// two bases have other ones, or one out of sight may have some.
    std::optional<std::vector<SymRef>> cpp_supplied(SymRef cls, std::string_view name,
                                                    extract::RefContext context);
    /// What cpp_supplied() gives, one per class a lookup: null when it is nullopt.
    struct CppMembers;
    struct CppSupplyAsked;
    using CppSupplied = std::shared_ptr<const CppMembers>;
    CppSupplied cpp_supplied(SymRef cls, std::string_view name, extract::RefContext context,
                             int depth, CppSupplyAsked& asked);
    bool cpp_free_address();
    bool cpp_plain_address(SymRef cls);
    bool cpp_plain_address(SymRef cls, int depth, CppAsked<bool>& asked);
    bool cpp_standard(const CppValue& value);
    /// `std`, named at `at` in `file`, is the standard library's namespace.
    bool cpp_std_at(FileId file, std::uint32_t at, std::uint32_t enclosing);
    bool cpp_specialized(std::string_view whole);
    bool cpp_hidden_head(std::string_view path);
    CppValue cpp_unaliased(CppValue value);
    SymRef cpp_definition(SymRef cls) const;
    /// `doubt`: a specialization of the class may be the one.
    std::optional<SymRef> cpp_class(const CppValue& value, bool& doubt);
    // rust_names.cpp
    /// The definition the use at at_ is written in, when that is not `enclosing`.
    std::uint32_t rust_around(std::uint32_t enclosing) const;
    /// The module `def` is in, itself when it is one.
    RustSpace rust_space(std::uint32_t def) const;
    /// What `text` alone is inside `enclosing`.
    RustFound rust_visible(std::string_view text, RustNeed need, std::uint32_t enclosing);
    /// Where the innermost block of the module around `at` begins that calls a macro
    /// which may write items into it.
    std::optional<std::uint32_t> rust_macro_block(std::uint32_t at);
    /// Standard macro `name` may be another one in this file.
    bool rust_macro_renamed(Sid name);
    /// `path::name`.
    Outcome rust_path(std::string_view path, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing);
    Outcome rust_outcome(RustFound found) const;
    /// `member` is of an `impl` for `type`, not for one called the same.
    bool rust_impl_of(SymRef member, SymRef type);
    void rust_depend(RustTrace trace);

    /// A workspace-table entry this file may land on: not another file's
    /// internal-linkage definition, unless it is a header this file includes.
    bool reachable(const NameEntry& e);

    Sid consult(std::string_view text);

    /// A read or write of `text` inside a function declaring a parameter of
    /// that name: a local binding, never a reference to anything indexed.
    bool parameter_bound(std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) const;

    friend class CppLookup;
    friend std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref);

    const FileRecord& rec(FileId id) const { return ws_.records[id]; }

    bool is_final(SymRef ref) const {
        const auto& defs = rec(ref.file).surface().defs;
        return (defs.modifiers[ref.def] & extract::modifier::final_) != 0;
    }

    Workspace& ws_;
    FileId file_;
    const FileRecord& self_;
    const extract::FileFacts& facts_;
    /// Byte offset lookups are made from; kNone: the end of the file.
    std::uint32_t at_ = extract::kNone;
    /// What the C++ call being resolved passes; empty: no call, or unknown.
    std::optional<std::uint8_t> passed_;
    std::unique_ptr<CppLookup> cpp_;
    FlatSet<Sid>& consulted_;
    std::vector<std::string>& stems_;
    /// Re-export statements (file << 32 | import) whose stems are in stems_.
    FlatSet<std::uint64_t> stemmed_;
    FlatSet<Sid> rust_stems_;                     // in stems_
    std::optional<RustOpaqueBlocks> rust_opaque_; // worked out at the first use
    /// Definitions whose type is a path, walked one inside another (type_of).
    std::uint8_t walks_ = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
