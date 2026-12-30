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
//
// Here: that order, what a receiver is, and what any step asks of one language and forgets. What
// keeps answers for the next reference is a class of its own (cpp_lookup.hpp, ruby_lookup.hpp).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP

#include "analysis/resolve/project_config.hpp"
#include "asked.hpp"
#include "cpp_kept.hpp"
#include "cpp_names.hpp"
#include "file_set.hpp"
#include "keyword_args_fwd.hpp"
#include "outcome.hpp"
#include "qualified_names.hpp"
#include "reverse_names.hpp"
#include "rust_kinds.hpp"
#include "rust_macro_blocks.hpp"
#include "rust_paths.hpp"
#include "workspace.hpp"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Call;
class CppLookup;
class KotlinLookup;
class RubyLookup;
class PythonSuper;

class Lookup {
public:
    /// `consulted` and `stems` collect what the lookups depended on: names (ReverseNames) and
    /// import-spec stems of re-exports followed. `facts`: the file's full facts for resolve();
    /// its surface (FactsSource) is enough where no reference is read.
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

    /// The files each `alias` names, set in `imports`, this file's (imports_elixir.cpp).
    void elixir_imports(std::vector<ImportResolution>& imports);

    /// The same of each `use` of this Rust file (rust_names.cpp).
    void rust_imports(std::vector<ImportResolution>& imports);

    /// A type name resolved to exactly one class-like definition, or nullopt.
    std::optional<SymRef> type_named(std::string_view name, std::uint32_t enclosing,
                                     graph::Provenance& provenance);
    /// What that name leads to, the candidates too.
    Outcome types_named(std::string_view name, std::uint32_t enclosing);
    /// type_named() of `in`: heuristic where a place it is written in (TypeIn::also) says another.
    std::optional<SymRef> type_in(const TypeIn& in, graph::Provenance& provenance);

private:
    /// Whether a name can mean a definition.
    enum class Reach : std::uint8_t { no, maybe, yes };

    // lookup.cpp
    Outcome resolve_reference(std::uint32_t ref);
    /// by_name() for every language but C++ (cpp_lookup.hpp): there, what the name suggests.
    Outcome chain(std::string_view name, extract::RefContext context, std::uint32_t enclosing);
    // cpp_answers.cpp
    /// No file here defines, imports by using or hides `name`: no C++ scope can have it.
    bool cpp_unheard(Sid name) const;
    Workspace::CppCalled cpp_called(Sid name) const;
    /// `io` of `io::f()` is the class `target`, no nearer namespace.
    bool cpp_leads(std::uint32_t ref, SymRef target);
    bool cpp_plain(std::uint32_t function);
    bool cpp_undeclared_in(std::uint32_t function, Sid name) const;
    Outcome cpp_bare(std::string_view text, extract::RefContext context, std::uint32_t enclosing,
                     std::uint32_t call);
    // cpp_bare.cpp
    Outcome cpp_find_bare(std::string_view text, extract::RefContext context,
                          std::uint32_t enclosing, std::uint32_t call);
    /// `in_scope`, or what is out of sight when that is nothing.
    Outcome cpp_or_elsewhere(Outcome in_scope, std::string_view text, extract::RefContext context,
                             std::uint32_t enclosing);
    /// What the scopes have of a bare name, macros aside.
    Outcome cpp_in_scope(std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing, std::uint32_t call);
    /// A name no scope shows: what the workspace has of it, and in C what the linker finds.
    Outcome cpp_out_of_sight(std::string_view text, extract::RefContext context,
                             std::uint32_t enclosing);
    /// The macros called `text` of other files, none of which this one is seen to read.
    Outcome cpp_macros_elsewhere(std::string_view text) const;
    /// Reference `ref`, in the body of a `#define`: what no scope where that is used changes.
    Outcome cpp_macro_body(std::uint32_t ref);
    // cpp_given.cpp
    /// Reference `ref`, or what a macro makes of the argument it starts (CppFacts::given).
    Outcome cpp_given(std::uint32_t ref);
    /// What the macros called that at `at_` make of argument `index`; empty: not known.
    std::optional<extract::MacroArgument> cpp_makes(Sid macro, std::uint32_t index, int depth = 0);
    bool cpp_calls_function(Sid name, std::uint32_t enclosing);
    std::uint32_t cpp_macro_stretch();
    /// The same of macro `row` of `facts`, which hands it to other ones.
    std::optional<extract::MacroArgument>
    cpp_hands(const extract::FileFacts& facts, std::uint32_t row, std::uint32_t index, int depth);
    CppLookup& cpp();
    KotlinLookup& kotlin();
    RubyLookup& ruby();
    PythonSuper& python_super();
    // cpp_overloads.cpp
    /// The C++ call being resolved can mean `target`; true when either count is unknown.
    bool takes_arguments(SymRef target);
    /// `targets` without the overloads that cannot take the call, unless none can.
    void keep_viable(std::vector<SymRef>& targets);
    /// A base of `cls` this file does not prove, under whose name some class
    /// has a member `name`: a bare `name` in `cls` may be that one.
    /// `bare`: not the bases a template's parameter decides (Refs::guarded).
    bool base_may_have(SymRef cls, Sid name, bool bare);
    bool base_may_have(SymRef cls, Sid name, bool bare, Asked<bool>& asked);
    /// `found`, what a bare `name` in class template `cls` is by its bases, without what
    /// only a base that a parameter decides has.
    std::vector<SymRef> cpp_independent(SymRef cls, std::string_view name,
                                        extract::RefContext context, std::vector<SymRef> found);
    // cpp_entities.cpp
    /// One target for each C/C++ function. True when a C file's includes show a
    /// declaration: `targets` is then what they show, for certain.
    bool cpp_entities(std::vector<SymRef>& targets);
    bool namespace_function(SymRef ref) const; // `void ns::f() {}`, which is tagged a method
    Outcome local(Sid name, extract::RefContext context, std::uint32_t enclosing);
    Outcome imported(Sid name, std::string_view text, extract::RefContext context,
                     std::uint32_t enclosing);
    bool java_static_import_visible(SymRef member) const;
    /// variable_receivers.cpp, Java and Kotlin: a variable `text` may be in scope at `enclosing`
    /// beside this file's own bindings (an inherited field, a Java static import): not a class.
    bool variable_named(std::string_view text, std::uint32_t enclosing);
    bool held_in_function(std::string_view name, std::uint32_t enclosing); // as a value there
    std::vector<SymRef> java_static_members(std::span<const FileId> files, std::string_view type,
                                            std::string_view name, extract::RefContext context);
    Outcome same_module(Sid name, extract::RefContext context);
    /// Java, Kotlin, Scala: what `packages` have of the name here; `imported`: in any module.
    Outcome jvm_package(Sid, extract::RefContext, std::span<const Sid> packages, bool imported);
    /// PHP: what `Curl\Util` stands for at `enclosing`, whole, and the definition of it.
    std::string php_whole(std::string_view text, std::uint32_t enclosing);
    Outcome php_named(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    std::optional<Outcome> php_member(std::string_view receiver, bool path, std::string_view name,
                                      extract::RefContext context, std::uint32_t enclosing);
    // imports_swift.cpp
    Outcome swift_module(Sid name, extract::RefContext context);
    /// Of definitions in several modules, those of this file's own, else of
    /// the ones it imports; false when this file sees none of them.
    bool prefer_swift_module(std::vector<SymRef>& refs) const;
    bool swift_imports(SymRef ref) const; // an import of this file shows it
    Reach swift_sees(SymRef ref) const;   // whether its access level lets this file name it
    /// `o` without what this file may not name; a candidate where it is not sure.
    void limit_to_seen(Outcome& o) const;
    Outcome nested(std::string_view text, extract::RefContext context, std::uint32_t enclosing);
    Outcome global(Sid name, extract::RefContext context, bool member, bool instance_only = false,
                   std::uint32_t enclosing = extract::kNone);
    /// The members of the name, but for those of `owner`: `super.f()` is none of its own.
    Outcome global_past(SymRef owner, Sid name, extract::RefContext context,
                        std::uint32_t enclosing);
    // imports_elixir.cpp
    /// The key `name` of a struct: `of` is its module, or what holds one.
    Outcome elixir_field(std::string_view of, std::string_view name, std::uint32_t enclosing);
    bool elixir_module_name(std::string_view text) const;
    /// The whole name `text` stands for, through aliases and nesting.
    std::string elixir_module(std::string_view text, std::uint32_t enclosing, int depth = 0);
    Outcome elixir_named(const std::string& qualified, extract::RefContext context);
    /// `@limit`: the module's attribute as last set before here, never `def limit`.
    Outcome elixir_attribute(Sid name, std::uint32_t enclosing);
    Reach unseen(const NameEntry& e, std::uint32_t enclosing) const;

    // reexports.cpp
    /// `name` in the export tables of `files`, following re-exports where a file has none.
    Outcome in_exports(std::span<const FileId> files, std::string_view name,
                       extract::RefContext context);
    /// All that they have by it, whatever a use can mean of that; `at`: see python_exports().
    const Workspace::ExportWalk& exported(std::span<const FileId> of, Sid name, std::uint32_t at);
    const Workspace::ExportWalk& asked(const Workspace::ExportWalk& walk); // from here
    Outcome of_walk(const Workspace::ExportWalk&, extract::RefContext, bool called = false);
    bool says_default(std::span<const FileId> files); // `export default Till`, in each of them
    void walk_exports(std::span<const FileId> files, Sid sid, std::uint32_t depth,
                      std::vector<std::pair<FileId, Sid>>& visited, Workspace::ExportWalk& out);
    void follow(std::uint64_t statement); // (file << 32 | import): the answer depends on its files
    const std::vector<FileId>& leads_to(FileId file, std::uint32_t import); // until asked again

    CppKept cpp_kept_;
    int member_depth_ = 0; // kept across a base type's named static imports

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
    /// `Outer.Inner` whose first name this file resolves: `member` of the nested type (parked when
    /// it is not there); none when `Outer` is unresolved.
    Outcome nested_type_member(std::string_view type, std::string_view member,
                               extract::RefContext context, std::uint32_t enclosing);
    Outcome kotlin_qualified_member(std::string_view type, std::string_view member,
                                    extract::RefContext context, std::uint32_t enclosing);
    /// Kotlin: whether an extension `name` may be what `x.name()` on a `type` calls; `out`, when
    /// given, gets them (a cap and one past it).
    bool kotlin_extensions(std::string_view type, std::uint32_t enclosing, std::string_view name,
                           std::vector<SymRef>* out);
    /// The extensions `name` written on exactly `owner` (their receiver proven where each is
    /// written); a Kotlin class's member table holds them beside its members. nullopt: more of
    /// that receiver's name than one reference may look through.
    std::optional<std::vector<SymRef>> receiver_members(SymRef owner, std::string_view name,
                                                        extract::RefContext context);
    /// The class extension `def` of this file is written on (Defs::receiver), proven.
    std::optional<SymRef> extension_receiver(std::uint32_t def);
    /// C#: `members`, what `x.name` reaches on `cls` (x's class, proven as `certain` says), with
    /// the extension methods x may take instead. Certain: the one written on cls or a base, its
    /// namespace in scope here. One in scope beside a member: both.
    Outcome csharp_extensions(Outcome members, SymRef cls, graph::Provenance certain,
                              std::string_view name, extract::RefContext context,
                              std::uint32_t enclosing);
    /// C#: extension `e` may be called at `enclosing`: accessible there, its namespace around it,
    /// under a using, or under a global using of every project that compiles this file (yes), or of
    /// one that may (maybe; csharp_projects.hpp); and its assembly seen here (csharp_sees).
    Reach csharp_in_scope(SymRef e, std::uint32_t enclosing);
    /// C#: the types of the name a global using of this file's project shows.
    Outcome csharp_project_type(Sid name, extract::RefContext context, std::uint32_t enclosing);
    /// Namespace `space` in scope at `enclosing`; the global-using part cached per batch.
    Tri csharp_named(std::string_view space, std::uint32_t enclosing);
    /// What `e`'s file declares is seen here: CSharpProjects::visible, cached per batch.
    Tri csharp_sees(SymRef e);
    /// The bindings of `name` in the scopes around `enclosing`.
    std::vector<std::uint32_t> bindings_around(Sid name, std::uint32_t enclosing) const;

    std::uint32_t c_place(SymRef def) const; // where what `def` spells is looked up in C, for at_
    /// What `target` gives, a callee's type or a class's instance; `object`: `self` in it.
    std::optional<TypeIn> type_of(SymRef target, const TypeIn* object = nullptr);
    /// The function `name` calls from `enclosing`, or whose result a framework hands under it.
    Outcome callee_of(std::string_view name, std::uint32_t enclosing);
    /// One hop, every hop, and the end of a member path (types::FileTypes::foreign_path).
    std::optional<TypeIn> step(const TypeIn& in, std::string_view member);
    std::optional<TypeIn> walk(const TypeIn& at, std::string_view path);
    std::optional<TypeIn> follow(std::string_view path, const TypeIn& here, bool called);
    Outcome member_of_type(const TypeIn& in, std::string_view name, extract::RefContext context,
                           bool or_module = false); // `in` may be one, which starts a path
    /// A C typedef as the struct it names: the one it defines, or the one its definition column
    /// holds (`typedef struct S *T;`); itself otherwise (an anonymous struct's fields are its).
    std::optional<SymRef> c_typedef_target(SymRef type, graph::Provenance& provenance);
    std::optional<SymRef> proven_base(BaseRow at);
    std::optional<SymRef> named_base(const BaseRef& ref);
    std::vector<SymRef> member_of(SymRef owner, std::string_view name, extract::RefContext context,
                                  int depth, bool static_only = false);
    /// member_of; where a call finds no method there, the field that may hold what it calls.
    std::vector<SymRef> called_on(SymRef owner, std::string_view name, extract::RefContext context);
    /// Member `name` of what `this`, or `super`, is in `enclosing`, inside of `owner`.
    Outcome of_this(SymRef owner, bool super, std::string_view name, extract::RefContext context,
                    std::uint32_t enclosing);
    /// The member `name` of its nearest base that has one, where each up to there is proven.
    std::vector<SymRef> above(SymRef owner, std::string_view name, extract::RefContext context);
    /// What `base`, one of `parent_count`, gives is what Python finds first.
    bool ordered_python_member(std::string_view language, std::size_t parent_count, SymRef base,
                               std::span<const SymRef> inherited) const;

    /// nullopt means an unresolved base could supply the member.
    std::optional<std::vector<SymRef>> find_member(SymRef owner, std::string_view name,
                                                   extract::RefContext context, int depth,
                                                   bool static_only = false);
    std::optional<std::vector<SymRef>>
    find_member(SymRef owner, std::string_view name, extract::RefContext context, int depth,
                bool static_only, Asked<std::optional<std::vector<SymRef>>>& asked);
    std::vector<SymRef> direct_members(SymRef owner, std::string_view name,
                                       extract::RefContext context, bool static_only);
    void drop_of_another(std::vector<SymRef>& members, SymRef owner); // members_apart.cpp
    Tri same_java_parameters(SymRef derived, SymRef inherited);
    /// The class a `self`/`this` inside `enclosing` means: a class-like ancestor, or the owner
    /// named by a qualified method (`impl Foo`, Go receivers: `Foo::m`, `Foo.m`).
    std::optional<SymRef> owner_of(std::uint32_t enclosing);
    /// Whether a bare name inside `enclosing` reaches the members of `cls`, a class-like def of
    /// this file: only through the language's implicit receiver (`receivers.implicit_self`), and in
    /// Ruby only in the innermost class. TypeScript's `name` in a method is never its class's.
    bool bare_reaches_members(std::uint32_t cls, std::uint32_t enclosing);
    /// `receiver<sep>name` by qualified name, looked up as C++ and Ruby do: in each class-like
    /// scope around `enclosing`, then at the top (`cache::f` in `ulsp::cli`: `ulsp::cache::f`).
    /// PHP `Shop\Store`: a class (`Shop\Store::m`), else a namespace (`Shop\Store\f`).
    Outcome qualified(std::string_view receiver, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing);
    /// `o`, found by a value's name, without what no value has. `declared`: as the type called so.
    Outcome members(Outcome o, bool declared) const;
    bool visible_from(std::uint32_t scope, std::uint32_t enclosing) const;
    Outcome imported_member(Sid receiver, std::string_view name, extract::RefContext context,
                            std::uint32_t enclosing);
    // module_names.cpp
    bool sees_by_import() const; // a file of this language sees of another only what it imports
    /// `target`, found by its qualified name alone, is another file's in such a language.
    bool unimported(SymRef target) const;
    bool same_package(SymRef target) const; // where files have one that no name says
    /// `path` leads through a name an import binds; yes: of nothing in the workspace.
    Tri behind_import(std::string_view path, std::uint32_t enclosing) const;
    /// `testing.T`: a type an import of this file takes from outside the workspace.
    bool external_type(std::string_view type, std::uint32_t enclosing);
    /// Import `row` binds `bound` to a module: a name with members, and no value of its own.
    bool binds_module(std::uint32_t row, std::string_view bound) const;
    std::vector<FileId> exporters(std::uint32_t row) const; // the files of the module it names
    /// The type `path` spells, every step proven: `Item`, `store.Finder`, `conf.Color.Shade`.
    std::optional<SymRef> type_at(std::string_view path, std::uint32_t enclosing, int depth = 0);
    /// `name` of the module this file's import binds to `module`, or to the start of it.
    Outcome module_member(std::string_view module, std::string_view name,
                          extract::RefContext context, std::uint32_t enclosing);
    std::vector<FileId> modules_at(std::string_view path, std::uint32_t enclosing); // `z.iso`
    /// Member `name` of the module or type `path` (`a.b`) spells; none when it is neither.
    Outcome through_path(std::string_view path, std::string_view name, extract::RefContext context,
                         std::uint32_t enclosing);
    /// Member `name` of what one of `files` makes and hands on (extract::made_of); parked: untold.
    Outcome of_made(std::span<const FileId> files, bool by_default, std::string_view name,
                    extract::RefContext context);
    /// Member `name` of `item`, which import `row` takes from its module.
    Outcome item_member(std::uint32_t row, std::string_view item, std::string_view name,
                        extract::RefContext context);
    /// Member `name` of what `value`, a variable of another module, holds; none: not proven.
    Outcome held_member(const Outcome& value, std::string_view name, extract::RefContext context);
    /// The imports of `name` in the innermost scope around `enclosing` that has one, in `held`.
    std::span<const std::uint32_t> imports_in_view(Sid name, std::uint32_t enclosing,
                                                   std::vector<std::uint32_t>& held) const;
    std::uint32_t place(std::uint32_t enclosing) const; // of a lookup there: at_, unless elsewhere
    // cpp_receivers.cpp, cpp_bases.cpp
    struct CppValue;
    /// Member `name` of what `expression` (extract/cpp_types.hpp) gives; none: class unproven.
    Outcome cpp_typed(std::string_view expression, std::string_view name,
                      extract::RefContext context, std::uint32_t enclosing);
    std::optional<CppValue> cpp_base(std::string_view base, std::uint32_t enclosing);
    std::optional<CppValue> cpp_step(const CppValue& on, std::string_view step);
    std::optional<CppValue> cpp_field(SymRef cls, std::string_view name);
    std::optional<CppValue> cpp_field(SymRef cls, std::string_view name,
                                      Asked<std::optional<CppValue>>& asked);
    std::optional<CppValue> cpp_value_of(std::span<const SymRef> targets, bool call);
    std::vector<SymRef> cpp_members(SymRef cls, std::string_view name, extract::RefContext context,
                                    bool& doubt);
    bool cpp_using_other(SymRef cls, std::string_view name, std::span<const SymRef> found);
    /// The members `name` of `cls` or of every base that has some; nullopt when two bases have
    /// other ones, or one out of sight may have some. `bare`: as in base_may_have().
    std::optional<std::vector<SymRef>> cpp_supplied(SymRef cls, std::string_view name,
                                                    extract::RefContext context, bool bare = false);
    /// What cpp_supplied() gives, one per class a lookup: null when it is nullopt.
    struct CppMembers;
    struct CppSupplyAsked;
    using CppSupplied = std::shared_ptr<const CppMembers>;
    CppSupplied cpp_supplied(SymRef cls, std::string_view name, extract::RefContext context,
                             CppSupplyAsked& asked);
    std::optional<Outcome> cpp_initialized(SymRef cls, std::string_view name);
    bool cpp_free_address();
    bool cpp_plain_address(SymRef cls);
    bool cpp_plain_address(SymRef cls, Asked<bool>& asked);
    bool cpp_standard(const CppValue& value);
    /// `std`, named at `at` in `file`, is the standard library's namespace.
    bool cpp_std_at(FileId file, std::uint32_t at, std::uint32_t enclosing);
    bool cpp_specialized(std::string_view whole);
    bool cpp_hidden_head(std::string_view path);
    CppValue cpp_unaliased(CppValue value);
    std::optional<CppName> cpp_alias(SymRef def) const; // its row of CppFacts::hidden
    /// The alias hidden name `e` is, is a definition too, found as one.
    bool cpp_alias_row(const CppName& e) const;
    SymRef cpp_definition(SymRef cls) const;
    /// `doubt`: a specialization of the class may be the one.
    std::optional<SymRef> cpp_class(const CppValue& value, bool& doubt);
    // rust_names.cpp
    /// The definition the use at at_ is written in, when that is not `enclosing`.
    std::uint32_t rust_around(std::uint32_t enclosing) const;
    std::uint32_t rust_def_at(std::uint32_t at) const; // the innermost around it, or kNone
    RustSpace rust_space(std::uint32_t def) const;     // the module it is in, itself when one
    /// What `text!(..)` at at_ is: by the text above it first, then as any other name.
    RustFound rust_macro(std::string_view text, std::uint32_t enclosing);
    /// What `text` alone is inside `enclosing`.
    RustFound rust_visible(std::string_view text, RustNeed need, std::uint32_t enclosing,
                           std::span<const std::uint32_t> without = {}); // RustBlocks
    /// Where the innermost block around `at` begins whose macros may write items into it.
    std::optional<std::uint32_t> rust_macro_block(std::uint32_t at);
    RustOpaqueBlocks rust_opaque_blocks();
    bool rust_macro_renamed(Sid name); // a standard one may be another in this file
    /// Macro `name`, called at `at`, is one of the workspace, all of which write no item.
    bool rust_macro_inert(Sid name, std::uint32_t at);
    /// `path::name`.
    Outcome rust_path(std::string_view path, std::string_view name, extract::RefContext context,
                      std::uint32_t enclosing);
    Outcome rust_outcome(RustFound found);
    /// What `type K = Kind;` stands for; `type` itself when it is no alias of the workspace's.
    SymRef rust_unaliased(SymRef type);
    /// The members `name` of every type a candidate `types` may be: candidates.
    Outcome rust_members_of_any(const Outcome& types, std::string_view name,
                                extract::RefContext context);
    /// `member` is of an `impl` for `type`, not for one called the same.
    bool rust_impl_of(SymRef member, SymRef type);
    /// Of one type's methods of a name, its own and not a trait's, where rustc takes that.
    void prefer_inherent(std::vector<SymRef>& found) const;
    /// The type that the `impl` around `def` of this file is for, qualified as `name`.
    std::optional<SymRef> rust_impl_type(std::uint32_t def, std::string_view name);
    /// What `value.name` may be, of any type: a method where it is called, else a field seen here.
    bool rust_reaches(const NameEntry& e, extract::RefContext context);
    /// No macro whose rules are not known is given the use at at_, nor what `o` says it means.
    bool rust_handed_on(const Outcome& o); // rust_given.cpp
    void rust_depend(RustTrace trace);

    /// Whether this file may land on it: an internal name of another only in a header it includes.
    bool reachable(const NameEntry& e);
    /// In a document each snippet has a language: Go's `abs` is not what Python calls.
    bool same_language(SymRef target) const;

    /// Of most candidates the entry tells, and their files are not looked at.
    bool same_language(const NameEntry& e) const {
        return !e.among_snippets || same_language(e.ref);
    }

    Sid consult(std::string_view text);
    std::optional<Sid> bound_here(std::string_view text) const; // as an import may bind it

    /// A read or write of `text` in a function with a parameter of that name: no reference.
    bool parameter_bound(std::string_view text, extract::RefContext context,
                         std::uint32_t enclosing) const;

    friend class AmbientModules;
    friend class BaseOrder;
    friend class ClosedSets;
    friend class CppLookup;
    friend class KotlinLookup;
    friend class RubyLookup;
    friend class PythonSuper;
    friend class PythonUses;
    friend class Overrides;
    friend class Constructors;
    friend class FunctionTypes;
    friend class GlobalTypes;
    friend class InheritedTypes;
    friend class Overloads;
    friend class PackagePaths;
    friend class Wrappers;
    friend class Providers;
    friend class LuaModules;
    friend class PhpMagic;
    friend class RustBlocks;
    friend class SharedPackages;
    friend class QuotedPrograms;
    friend std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref);

    const FileRecord& rec(FileId id) const { return ws_.records[id]; }

    Workspace& ws_;
    FileId file_;
    const FileRecord& self_;
    const extract::FileFacts& facts_;
    std::uint32_t at_ = extract::kNone; // offset looked up from; kNone: the file's end
    /// What the call being resolved passes, where that tells functions apart; empty: unknown.
    std::optional<std::uint8_t> passed_;
    std::vector<SymRef> miscounted_; // the functions in its place that take more or fewer
    Call* call_ = nullptr;           // in other languages, those of overloads.hpp
    std::unique_ptr<CppLookup> cpp_;
    std::unique_ptr<KotlinLookup> kotlin_;
    std::unique_ptr<RubyLookup> ruby_;
    std::unique_ptr<PythonSuper> python_super_;
    FlatSet<Sid>& consulted_;
    std::vector<std::string>& stems_;
    FlatSet<std::uint64_t> stemmed_; // re-exports (file << 32 | import) with stems in stems_
    FlatSet<Sid> rust_stems_;        // in stems_
    bool rust_value_ = false;        // asked of a value: `x.len` is the field, `x.len()` the method
    Reading reading_ = Reading::either;             // of the read that is resolved
    MemberSide side_ = MemberSide::either;          // whose members direct_members() gives
    const RustOpaqueBlocks* rust_opaque_ = nullptr; // of ws_.rust_opaque, at the first use
    std::map<std::pair<FileId, std::uint32_t>, RustHands> rust_hands_; // of those asked
    static constexpr std::uint8_t kMaxWalks = 4; // types that lead through others: no cycle
    std::uint8_t walks_ = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_LOOKUP_HPP
