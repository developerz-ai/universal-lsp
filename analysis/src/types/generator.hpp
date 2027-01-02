// Constraint generation: one walk over a tree, reading each node through
// its type rule (rules.hpp). Scopes and let-generalization live here; the
// solver only sees terms and constraints.
//
// Recursion follows the tree and is capped twice: at kMaxNodeDepth levels
// (kMaxExprDepth for expressions, which spend two frames per node: expr ->
// call -> expr), and at kMaxWalkStack bytes of stack below where the walk
// began. A deeper subtree is unknown. The level caps make the answer the same
// on every compiler; the byte cap is what guarantees no input overflows the
// stack, since a level costs whatever frame size the compiler gives it.
#ifndef ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP
#define ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP

#include "analysis/parse/children.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "analysis/types/infer.hpp"
#include "analysis/types/rule_index.hpp"
#include "checks.hpp"
#include "expected.hpp"
#include "generator_scopes.hpp"
#include "unnamed_types.hpp"
#include "walk_limits.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace ulsp::analysis::types::detail {

class Generator {
public:
    Generator(const RuleIndex& index, std::string_view source, Solver& solver,
              std::vector<Site>& sites, Checks& checks, const InferOptions& options);

    /// Walks the tree from `root`; false when cancelled.
    bool run(TSNode root);

    std::vector<Implemented>& implemented() noexcept { return expected_.implemented(); }

private:
    friend class Expected;
    friend class GoTypes;
    friend class MacroTokens;
    friend class UnnamedTypes;
    using Rows = RuleIndex::Rows;

    // generator.cpp: statements, declarations, functions, classes.
    void visit(TSNode n, int depth);
    void children(TSNode n, int depth);
    void comprehension(TSNode n, const NodeRule& r, int depth);
    /// A `scope` row: `value` read before it opens, what follows `body` after
    /// it closes, `name` (or each `names` child's) declared with no type.
    void scope(TSNode n, const NodeRule& r, int depth);
    /// A `declares` row: `value` read first; the names typed by `annotation`, as an element
    /// of `object`, or not at all; with `body`, in force there only.
    void declares(TSNode n, const NodeRule& r, int depth);
    /// Python: `n` is the `store() as s` of a `with`, and is read.
    bool enters(TSNode n, const NodeRule& r, int depth);
    /// The one name of a loop's `target` that is given an element; null for a pattern.
    TSNode element_name(TSNode target);
    /// What the array `subject` holds, read by `n`, an `index` or a loop.
    TermId element_of(TermId subject, TSNode n, std::string_view step);
    /// The value of `n`, read for one of its elements: a list with a name stays its own.
    TermId read_list(TSNode n, int depth);
    /// The value of `n`; of a name that no scope binds what the resolver says (scripts, Python).
    TermId held_value(TSNode n, int depth);
    /// A `declares` row with `present` (conditions.cpp): each name of `name`
    /// has the `present` child after it, not null (Swift `if let a = x`).
    void condition_bindings(TSNode n, const NodeRule& r, int depth);
    /// A `declares` row with `alternatives`, C's `#ifdef X`: whether it was one, and is read.
    bool preprocessed(TSNode n, const NodeRule& r, int depth);

    void hoist(TSNode block, int depth, Assigned* assigned = nullptr);
    /// The types that stand among a class's `members`: names of its whole body, wherever in it
    /// they are written.
    void hoist_types(std::span<const TSNode> members, int depth = 0);
    /// Python: the names `block` imports or assigns, each with the start byte of
    /// its last such binding. A class or function of that name is not what the
    /// name is wherever it is read.
    StringMap<std::uint32_t> assigned_names(TSNode block);
    /// `const { Till } = require("./till")`, `await import("./till")` (JavaScript): an import,
    /// whose names are the resolver's to know, as those of an `import` statement are.
    bool required_module(TSNode n, const NodeRule& r);
    /// `n`, the `import` of `import("./till")`: what the call gives; unknown for any other node.
    TermId loaded_module(TSNode n);
    /// `class A` has a companion that can be called (Kotlin).
    bool callable_companion(TSNode n, const NodeRule& r);
    /// The name of the class `n` declares, or adds to: `Guard` of `impl<'a, T> Guard<'a, T>`.
    TSNode class_name(TSNode n, const NodeRule& r) const;
    Sym declare_class(TSNode n, const NodeRule& r);
    /// Rust's `impl<A, B> Pair<B, A>`: which parameter of `Pair` each of its own is.
    std::vector<TermId> impl_parameters(TSNode n, const NodeRule& r, Sym sym);
    /// `at`: where it is declared. `generic`: it has type parameters, so it may be
    /// spelled like the type the language's own arrays or promises have, and is not
    /// that one.
    Sym declare_nominal(std::string_view spelling, std::uint32_t at, bool generic = false);
    /// C: `node` of `struct node`, apart from a typedef of that name (extract::kTag).
    std::string tag_name(TSNode name) const;
    /// The value of the whole expression, with `agreeing_writes`; else unknown. `inherited`: the
    /// annotation a declaration gives each of its declarators (Java `Store a, b;`), or kNoId.
    TermId binding(TSNode n, const NodeRule& r, int depth, TermId inherited = kNoId);

    /// More named children than one name and the `others` beside it (the annotation, the value)
    /// account for: the `name` field may hold several. Counted, never walked: it costs nothing.
    bool holds_several(TSNode n, const NodeRule& r, std::uint32_t others) const {
        return !r.name.empty() && ts_node_named_child_count(n) > 1U + others;
    }

    /// The children of `n` in field `name`, in order (Go `a, b int`).
    std::vector<TSNode> fields(TSNode n, const std::string& name);
    /// `path` in a grammar with no such field: steps joined by `/`, each a
    /// field, a child node's type, or a token for what follows it.
    TSNode part(TSNode n, std::string_view path) const;
    /// What a call is given beside its argument list: a trailing lambda,
    /// whose `self` the callee may choose (`rebinds_self`). Whether there was one.
    /// Only for a row whose `arguments` is a path: the lambda is in its first step.
    bool trailing(TSNode n, const NodeRule& r, std::string_view callee, int depth);
    /// Runs `body` where `self` is another object, not known which.
    void on_other_self(const std::function<void()>& body);
    /// Declares `self`, `static` and `parent` in a class body, unknown without
    /// a class; the type the instance has there (TypeRules::self_name).
    TermId declare_self(Sym klass);
    /// A bare name here may be a member of the class around it.
    bool own_members() const;
    /// What a member is read of: a name nothing here declares may be a type.
    TermId receiver(TSNode n, int depth);
    /// The children of `n` of type `names` that a `binding` row reads: the
    /// declarators of a declaration, or none.
    std::vector<TSNode> declarators(TSNode n, const NodeRule& r);

    /// `let a = x, b: T = y` (Swift): `name` is a path through a field `n`
    /// holds more than once; each starts a declarator, the annotation and
    /// value after it its own. Fewer than two: none.
    std::vector<Declarator> side_by_side(TSNode n, const NodeRule& r);
    /// `global`: a new name an assignment binds is a global, not a local.
    /// The type the target holds, with `agreeing_writes`; else kNoId.
    TermId bind_target(TSNode target, TermId value, TermId annotated, bool declare, bool global,
                       int depth);
    void named_function(TSNode n, const NodeRule& r, int depth);
    TermId function(TSNode n, const NodeRule& r, TermId self, int depth, TermId* result);
    /// Declares the parameters; returns how many arguments they take. With
    /// `own`, they are the children of that node type of `list` (the function
    /// itself, Swift's), the rest of it no parameter.
    Arity parameters(TSNode list, std::vector<TermId>& out, int depth, std::string_view own = {});
    /// The node holding a function's parameters, and, when they are its own
    /// children (`parameters` names the node type a `parameter` row
    /// describes), that node type.
    std::pair<TSNode, std::string_view> parameter_list(TSNode n, const NodeRule& r);
    /// One `class_member` read through a wrapper no row describes (Python's
    /// `decorated_definition`): a decorator may change it, so it is unknown.
    bool wrapped_member(TSNode m, Sym klass, TermId self, int depth);
    /// A binding in a class body (Python `limit: int = 10`): a member.
    void class_binding(TSNode m, const NodeRule& r, Sym klass, int depth);
    /// `m` carries the token `modifier`, directly or one level down in a
    /// child no row describes (Java's `modifiers`).
    bool modified(TSNode m, const std::string& modifier) const;
    /// Before a class's members are read: its declared fields, as names its
    /// methods read without `this` (Java), whatever the order they come in.
    void declare_fields(std::span<const TSNode> members, Sym klass);
    /// `func (s *Store) Get()`: a method declared outside its type (Go).
    void receiver_method(TSNode n, const NodeRule& r, TSNode receiver, int depth);
    /// The function takes the instance as a parameter of its own (Rust `&self`).
    bool takes_instance(TSNode m, const NodeRule& r);
    /// A member `slot` declared with an annotation `note` and a `value`;
    /// `absent`: an object may not have it (`x?: T`).
    /// `said`: what its doc comment says it is, in place of a note, or kNoId.
    void member_value(TermId slot, TSNode note, TSNode value, int depth, bool absent = false,
                      TermId said = kNoId);
    /// `constructor(private repo: Repo)`: `repo` is a member too.
    void parameter_properties(TSNode m, const NodeRule& r, Sym klass, TermId f);
    /// A new entry in Checks::functions.
    std::uint32_t declare_arity(const Arity& arity);
    /// Whether a parameter's default `value` is the null literal.
    bool null_default(TSNode value) const;
    void klass(TSNode n, const NodeRule& r, int depth);
    /// `type A = B` with B a type the annotation rows read: A is an alias.
    bool alias(TSNode n, const NodeRule& r);
    /// TypeScript's `interface A {}` and `type A = {}` in a function: a type, and no value.
    bool type_alone(TSNode n) const;
    bool type_hides(std::string_view name) const; // one is nearer than any value of the name
    /// A type parameter is, where types and values share their names: `T()` makes one of no class
    /// that is called `T`.
    bool parameter_hides(std::string_view name) const;
    /// Rust: the type of the alias itself, for whoever reads a value of it.
    void alias_type(TSNode n, const NodeRule& r, int depth);
    /// `class App(val repo: Repo)`: the members its header declares.
    void header_members(TSNode n, const NodeRule& r, Sym sym, TermId self, int depth);
    /// Runs `body` where the header's parameters that are no members are names:
    /// the value of a field, Kotlin's `init`.
    void with_header(TSNode value, const std::function<void()>& body);
    /// Tells the solver the name of every extension, before any member is read.
    void find_extensions(TSNode root);
    void bases(TSNode n, const NodeRule& r, Sym sym, int depth);
    /// `self`: the instance type members see (`Box<T>` in `class Box<T>`).
    void class_member(TSNode m, Sym klass, TermId self, int depth);
    void find_metatable_classes(TSNode root);

    // patterns.cpp
    /// What `value` hands on by `step`, a syntax or a pattern's name (extract::kSyntaxStep).
    TermId unwrap(TermId value, std::string_view step, TSNode at);
    TermId awaited(TermId value, TSNode at, std::string_view rule);
    /// The names of a pattern that a value of `type` matches, each with what it takes of it.
    void bind_pattern(TSNode pattern, TermId type, int depth);
    void declare_typed(TSNode name, TermId type);
    /// What the function `argument`, the `place`-th of `method` of `object`, is given, or kNoId.
    TermId passed_by(TermId object, std::string_view method, std::size_t place, TSNode argument);
    /// `Arc::new(row)`: a library type made around `args`, or kNoId.
    TermId wrapped_in(TSNode maker, std::string_view method, std::span<const TermId> args);
    /// `db::repo` of `db::repo::load()`: a module or a type of another file, or kNoId.
    TermId path_receiver(TSNode n, const NodeRule& r);

    // values.cpp
    TermId nil();
    /// A bare `return` gives a value: the language has no function without one.
    bool bare_return_null() const;
    /// Whether a user type may define an operator's result (C# `operator ==`).
    bool user_operators() const;
    /// `result`, the type an operator row gives, where every operand is a
    /// primitive or the language lets no user type define the operator.
    TermId built_in(TermId result, std::span<const TermId> operands, TSNode at);
    /// The block may end without a `return` or a throw as its last statement.
    /// An `if` whose every branch returns is taken to run off it too.
    bool runs_off(TSNode block);
    /// `type`, or the first of the null-like ones.
    TermId or_null(TermId type);
    /// `n` as the last statement of a body: a `return` gives no value here.
    TermId value(TSNode n, int depth);
    TermId sequence(TSNode n, const NodeRule& r, int depth);
    TermId branch(TSNode n, const NodeRule& r, int depth);
    /// Its labels as members of the selector's type (switches.cpp).
    TermId switch_(TSNode n, const NodeRule& r, int depth);
    /// The one type all of `values` have.
    TermId agreed(std::span<const TermId> values, TSNode at, std::string_view rule);
    TermId open_slot();
    void track(TermId type);
    /// `value` is written to `slot`; nothing when its type is declared.
    void write(TermId slot, TermId value, TSNode at, std::string_view rule);
    /// After the walk: each slot's type is what its writes agree on.
    void close_slots();
    /// Writes `value` to the name `target`, declaring it when it is new;
    /// returns the name's type.
    TermId write_name(TSNode target, TermId value, TermId annotated, bool constant);

    // rebinds.cpp: names given a value that nothing types.
    /// A name and a member have no type of their own, and nobody checks what they are
    /// given: Python, JavaScript, Lua.
    bool holds_anything() const { return holds_anything_; }

    bool script() const { return rules_.style == Style::typescript; } // and JavaScript

    /// A value that may be anything there, and so may whatever is said to hold it.
    TermId untyped();
    /// Others may have the object: nobody says what a list of it holds from then on.
    void hand_on(TermId value);
    void hand_on(Binding& name);
    /// `x` is the variable that `target` declares, or assigns first.
    void new_variable(TSNode target, TermId x, bool declares, bool global);
    /// The names of a pattern, each a new one.
    void declare_unknown(TSNode pattern);
    // destructuring.cpp: the names of one that takes a value of `type` apart.
    void take_apart(TSNode pattern, TermId type, int depth);
    void take_member(TSNode part, TermId type, int depth);
    /// JavaScript's `var api`: whether it writes to a variable that its function has, which
    /// one in a block is made to be.
    bool writes_var(TSNode target);
    /// The names in an assigned pattern hold something, not known what.
    void overwrite_unknown(TSNode pattern, int depth);
    void overwrite_name(TSNode n, std::string_view name);
    void given(std::string_view name, TermId value = kNoId, bool by_import = false);
    /// `for x in all`: the name holds `value`, a variable that nothing else holds, from there
    /// on; `declares`: it may be a new one.
    void overwrite_with(TSNode target, TermId value, bool declares, int depth);
    /// Python: the names an import or a pattern of `case` binds, `n` alone, not what it holds.
    std::vector<TSNode> bound_names(TSNode n, RuleIndex::Binds binds);
    /// Python: `n` is one of those, or a `global`, and is read.
    bool rebinds(TSNode n, RuleIndex::Binds binds, int depth);

    // self_calls.cpp
    TermId member_slot(Sym klass, std::string_view name, bool is_static);
    /// The slot of a variable of `self` (Ruby `@store`), or kNoId.
    TermId own_variable(TSNode n);
    TermId constant(TSNode n);
    /// A bare name no local binds.
    TermId self_call(TSNode at, std::span<const TermId> args);
    /// `receiver.method(args) { block }`.
    TermId message(TSNode n, const NodeRule& r, int depth);
    void open_class(TSNode n, const NodeRule& r, int depth);
    void open_member(TSNode m, bool is_static, int depth);
    void open_method(TSNode m, const NodeRule& r, bool is_static, int depth);
    /// A method whose class, or whose final form, is not known.
    void unowned_method(TSNode n, const NodeRule& r, int depth);
    void attribute_member(TSNode symbol, const AttributeRule& r, Sym klass, bool is_static);

    Runs runs_at(TSNode n) const;
    /// What `name` names to code that runs `when`: unknown where that
    /// depends on which point it runs at, kNoId where nothing of this file.
    TermId declared_constant(std::string_view name, bool absolute, Runs when);
    void first_declared(const std::string& path, std::uint32_t from);
    /// A body calling one of TypeRules::ancestor_calls (`include Mixin`).
    bool adds_ancestor(TSNode body);
    std::string type_path(std::string_view name, std::string_view owner) const;
    void find_declared_types(TSNode root);
    /// The name of the class `n` makes (`Point = Struct.new(:x)`), or null.
    TSNode factory_class(TSNode n) const;

    // expressions.cpp
    TermId expr(TSNode n, int depth);
    TermId annotation(TSNode n, int depth);
    /// The type that `path`, `Outer.Inner` or `p1.Base`, is; its first name ends at `dot`.
    TermId nominal_path(std::string_view path, std::size_t dot, int depth);
    /// Among types, and none (AnnotationForm::none).
    bool no_type(TSNode n) const;
    /// doc_types.cpp: what the comment above `n` says in `@tag {T}` (of `name`, with one),
    /// or kNoId (TypeRules::doc_types).
    TermId documented(TSNode n, std::string_view tag, int depth, std::string_view name = {});
    /// `handed`: whoever reads it may keep the object, and put anything into it if it is a list.
    TermId identifier(TSNode n, const NodeRule& r, bool handed = true);
    /// The primitive a literal is: the row its prefix picks, else the default.
    std::string_view literal(TSNode n) const;
    /// `gives_object`: called, it gives `object` back unless the type of that
    /// has a member of this name (Kotlin `apply`).
    TermId member(TSNode n, const NodeRule& r, int depth, TermId* object,
                  bool gives_object = false);
    /// `obj.property`, read at `at`: the member's type.
    TermId read_member(TermId obj, TSNode property, TSNode at, bool value = false,
                       bool gives_object = false);
    /// What a property is called among a class's members.
    Sym property_symbol(std::string_view name);
    TermId call(TSNode n, const NodeRule& r, int depth);
    TermId construct(TSNode n, const NodeRule& r, int depth);
    void macro(TSNode n, const NodeRule& r, int depth); // macro_tokens.cpp
    TermId record(TSNode n, const NodeRule& r, int depth);
    TermId table(TSNode n, const NodeRule& r, int depth);
    TermId operation(TSNode n, int depth);
    /// The part of `type` that `part` names, for the value of `n`.
    TermId narrowed(TermId type, Narrow part, TSNode n, std::string_view rule,
                    TermId value = kNoId);
    /// `type`, read through `object` by the `member` or `call` node `n`: null too when the object
    /// may be and `n` says so (`a?.b`), and so is what the rest of the chain reads of that.
    TermId read_through(TSNode n, const NodeRule& r, TermId object, TermId type);
    /// The row is `optional`, and where it names tokens `n` has one of them.
    bool optional(TSNode n, const NodeRule& r);

    // Helpers.
    Rows rows(TSNode n) const { return index_.rows(n); }

    /// The node's row outside annotations, or null.
    const NodeRule* rule(TSNode n) const { return rows(n).outside; }

    /// The node's `annotation` row, or null.
    const NodeRule* annotation_rule(TSNode n) const { return rows(n).annotation; }

    /// Every argument is one a row describes (no spread, no keyword).
    bool plain(std::span<const TSNode> args) const;
    std::string_view text(TSNode n) const;
    /// What `name` (a field or a path) selects; a C declarator there, the
    /// name inside it.
    TSNode field(TSNode n, const std::string& name) const;
    /// What `name` selects, a declarator itself.
    TSNode raw_field(TSNode n, const std::string& name) const;

    // declarators.cpp: C's `*p`, `p[3]`, `(*p)(int)` around a name.
    /// The name `d` declares, through every declarator row around it.
    TSNode named_by(TSNode d) const;

    /// `d` read down to its name, `type` made into what that name has.
    Declared declared(TSNode d, TermId type);
    /// Every name a C declaration declares, each with its own type and value;
    /// a prototype's name a function, its definition type what it returns.
    void declarations(TSNode n, const NodeRule& r, int depth);
    /// Every member a C field declaration declares (`int x, *next;`).
    void declarator_members(TSNode m, const NodeRule& r, Sym klass, TermId self, int depth);
    /// `d` makes no array or function of the type: `*p`, `(p)`.
    bool only_pointers(TSNode d) const;
    std::vector<TSNode> named(TSNode n);
    /// Every child of `n`, tokens included. ts_node_child(n, i) counts from the
    /// first one each time: a loop over it reads a wide node once per pair.
    std::vector<Child> all(TSNode n);

    /// Calls `fn(node, field)` for each; a narrow node, the usual one, costs
    /// no list. `fn` may read other nodes.
    template <class Fn>
    void each_child(TSNode n, Fn fn) {
        auto children = parse::children(n);
        if (children.size() < kWide) { // read by index: no cursor is opened
            for (auto child = children.begin(); child != children.end(); ++child) {
                fn(*child, child.field());
            }
            return;
        }
        for (const auto& c : all(n)) {
            fn(c.node, c.field);
        }
    }

    Provenance why(TSNode n, std::string_view rule) const;
    void equal(TermId a, TermId b, TSNode at, std::string_view rule);
    void flows(TermId a, TermId b, TSNode at, std::string_view rule);
    void site(TSNode n, SiteKind kind, TermId type);
    Binding* lookup(std::string_view name);
    /// `outer`, a member of the class `around`, as read from here: an
    /// inherited member of that name comes first, class by class inwards.
    Binding* past_bases(std::string_view name, const std::vector<Scope>::reverse_iterator& around,
                        Binding outer);
    /// The innermost parameter or alias, read on first use, or kNoId.
    TermId named_type(std::string_view name, int depth);
    /// The alias `name`, declared in scope `scope` and not read yet: its type.
    TermId expand_alias(std::size_t scope, std::string_view name, int depth);
    void return_value(TermId value, TSNode n);
    bool yields(TSNode body);
    bool hands_on(TSNode n, int depth); // provided.cpp
    void declare(std::string_view name, Binding b);
    /// Opens a scope declaring `type_params`; returns their terms in order.
    std::vector<TermId> push_scope(TSNode type_params, std::span<const TermId> canonical = {});

    void pop_scope() {
        variables_.resize(scopes_.back().variables);
        scopes_.pop_back();
    }

    bool cancelled();

    bool too_deep(int depth) const noexcept { return walk_.over(depth); }

    /// The type `self` has in `function T:m()`: the class instance when `T`
    /// is a metatable class, else `T` itself.
    TermId self_of(TSNode object, TermId object_type);

    const RuleIndex& index_;
    const TypeRules& rules_;
    std::string_view source_;
    Solver& solver_;
    TypeStore& store_;
    std::vector<Site>& sites_;
    Checks& checks_;
    const std::stop_token& stop_;
    Provisions provided_;
    const bool holds_anything_;
    /// The type the next function's first parameter has (a method's
    /// instance, Python `self`), or kNoId.
    TermId receiver_first_ = kNoId;
    /// The function whose parameters are read next: its comment may type them.
    TSNode parameters_of_{};
    /// The arity of the function `function()` generated last.
    Arity last_arity_;
    bool cancelled_ = false;
    WalkDepth walk_; // since run()
    std::uint32_t visited_ = 0;

    /// The one named() and all() step with: one allocation per file. A caller
    /// must not keep it across another call of theirs.
    parse::TreeCursor& cursor();
    std::optional<parse::TreeCursor> cursor_;
    StringMap<bool> metatable_classes_;
    /// The names read, not only as `all` of `all[0]`, where nothing around has declared them.
    FlatSet<std::string_view> unbound_;
    /// Python: the variables of the scopes around the walk, a scope's own from
    /// Scope::variables on. `from lib import *` may bind any of those again.
    std::vector<TermId> variables_;
    /// A value read through `?.` -> the object that may have been null.
    FlatMap<TermId, TermId> through_;
    /// Path -> type, with TypeRules::nested_types; the paths around the walk.
    StringMap<Sym> declared_types_;
    /// Path -> the slot of a constant the file assigns, a class or not: each
    /// assignment is a write to it, and so is a class of that path.
    StringMap<TermId> constants_;
    /// Path -> the first byte from which a class or constant of it exists:
    /// what runs before that names an outer one, or none.
    StringMap<std::uint32_t> declared_from_;
    /// Paths of classes with an ancestor besides the top level: a superclass,
    /// or one of TypeRules::ancestor_calls in a body of theirs.
    StringMap<bool> with_ancestors_;
    /// Names of TypeRules::never that a method of this file has.
    StringMap<bool> own_never_;
    std::vector<std::string> owners_;
    /// The module around the walk: where a type's name is looked up from.
    Sym nesting_ = kNoId;
    std::uint16_t place_ = 0; // TypeStore::place of it
    /// Parameters of the class header that are no members of it.
    std::vector<std::pair<std::string, TermId>> header_;
    std::vector<Body> bodies_;
    std::vector<Slot> slots_;
    FlatMap<TermId, std::size_t> slot_index_;
    /// Part of the file was too deep to read.
    bool incomplete_ = false;
    std::vector<Scope> scopes_;
    std::size_t annotation_cutoffs_ = 0;
    std::vector<Fn> fns_;
    Expected expected_{*this};
    UnnamedTypes unnamed_{*this};
    /// The `this` of the innermost class member being generated, or kNoId.
    std::vector<TermId> self_;
    /// What the switches around take apart, innermost last.
    std::vector<TermId> matched_;
    /// What the function read next is called with (passed_by), or kNoId.
    TermId passed_ = kNoId;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP
