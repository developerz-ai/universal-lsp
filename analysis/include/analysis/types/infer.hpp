// Tier 3 for one file: constraints generated from a tree by the language's
// type rules, solved, and kept as typed sites — byte spans with a type and
// the constraints that explain it. What hover, inlay hints and receiver
// typing (annotate.hpp) read.
#ifndef ULSP_ANALYSIS_TYPES_INFER_HPP
#define ULSP_ANALYSIS_TYPES_INFER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/rule_index.hpp"
#include "analysis/types/rules.hpp"
#include "analysis/types/solver.hpp"

#include <tree_sitter/api.h>

#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

enum class SiteKind : std::uint8_t {
    /// A name, declared or used: its type.
    name,
    /// `x.m`, the span of `m`: the member's type.
    member,
    /// `x.m`, the span of `m`: the type of `x`.
    receiver,
    /// `x.m`, the span of `m`: whose `m` it is, the type of `x` does not decide
    /// (Kotlin: an extension of `T?` may be meant, a local one too).
    undecided,
    /// A definition's name: a function's return type, a field's or
    /// variable's type.
    def_type,
    /// A name declared without an annotation: where an inlay hint goes.
    declared,
};

struct Site {
    extract::Span span;
    SiteKind kind = SiteKind::name;
    /// Where the site looks a type's name up from (TypeStore::place).
    std::uint16_t place = 0;
    /// The site's variable or term as generated: what `explain` starts from.
    TermId origin = 0;
    /// The solved type.
    TermId type = 0;
};

/// What a framework calls and hands on (extract::kProvided), by where the names begin, sorted.
struct Provided {
    /// The parameters without a type that it fills.
    std::vector<std::uint32_t> parameters;
    /// The functions whose result it hands on.
    std::vector<std::uint32_t> providers;
};

/// A method in an object literal, `tick` of `{ tick() {} }`, and what the code around the literal
/// says its type is (expected.cpp).
struct Implemented {
    extract::Span name;
    TermId type = 0;
};

struct InferOptions {
    std::uint64_t budget = kDefaultBudget;
    std::stop_token stop;
    Provided provided{};
};

/// One step of a type's explanation.
struct Reason {
    Provenance where;
    /// The constraint's other side, rendered: what was equated or read.
    std::string detail;
};

/// A hover's answer.
struct TypeAt {
    extract::Span span;
    std::string type;
    std::vector<Reason> why;
};

/// A diagnostic the engine is certain of: `type.arity`, `type.member`.
struct TypeDiagnostic {
    extract::Span span;
    std::string code;
    std::string message;
};

/// An inlay hint: `: <type>` after the name ending at `offset`.
struct TypeHint {
    std::uint32_t offset = 0;
    std::string label;
};

/// Whether what a Python name may be beside what an import binds it to has a member.
enum class Beside : std::uint8_t {
    nothing, // it is nothing else, or nobody saw all that it is
    lacks,   // none of it has one
    may_have,
};

class FileTypes {
public:
    FileTypes(const TypeRules& rules, std::uint64_t budget);
    FileTypes(const FileTypes&) = delete;
    FileTypes& operator=(const FileTypes&) = delete;
    FileTypes(FileTypes&&) = delete;
    FileTypes& operator=(FileTypes&&) = delete;
    ~FileTypes() = default;

    const TypeRules& rules() const noexcept { return rules_; }

    /// The budget ran out (or the job was cancelled): every type is unknown.
    bool exhausted() const noexcept { return solver_.exhausted() || cancelled_; }

    /// Sites in span order (begin asc, then end desc).
    std::span<const Site> sites() const noexcept { return sites_; }

    std::span<const Implemented> implemented() const noexcept { return implemented_; }

    /// Nothing is known: unknown, or a variable nothing constrained.
    bool known(TermId type) const;
    /// `type` spelled the way the language's hovers spell it.
    std::string render(TermId type) const;
    /// What `site`'s type is called means the same type where `site` is.
    bool readable(const Site& site) const;
    /// The class whose `self` `type` is, an instance of whatever the method is called on; empty
    /// for any other type.
    std::string_view self_of(TermId type) const;

    /// What was solved as `origin` is an object of a class, or `self`: which, of one of a class
    /// below, nobody can say.
    bool self_or_other(TermId origin) const { return solver_.either(origin); }

    /// Python: `path` begins with `api` of `try: from lib import api`, `except ImportError:
    /// api = make()`. Has what `make` gives what is read of it, `name` if nothing before? `given`:
    /// how many statements of the module give that name a value (extract::gives_a_value).
    Beside beside_import(std::string_view path, std::string_view name, std::size_t given) const;
    /// The nominal name a receiver of `type` has ("Store" for
    /// `Store | undefined`), or empty.
    std::string nominal_name(TermId type) const;
    /// The path of a type that another file says, `makeRepo()` too, as an argument has it.
    std::string argument_path(TermId type) const;
    /// The name of a type the rules list as built in, where the language's files write
    /// extensions of one (Kotlin: `String` of `"a"`); empty for any other.
    std::string_view built_in(TermId type) const;
    /// nominal_name() with what a library type hands on (extract::wrapped): `Option<Row>`, and
    /// `[]<Row>` for an array, which has no name of its own. TypeScript's `Promise<this>` as a
    /// member of the class `within` says it: `Promise<self>`.
    std::string hint(TermId type, std::string_view within = {}, int depth = 0) const;
    /// Where the name of a type stands that nominal_name() has no answer for, being
    /// declared in a function or a block; kNoId for any other type.
    std::uint32_t declared_at(TermId type) const;
    /// A receiver of `type` may be the language's null, and that null answers
    /// calls of its own (Ruby's `nil.to_s`; a gem may add any): no one class
    /// has the member sent to it.
    bool null_answers(TermId type) const;
    /// The callee of an external type, or empty.
    std::string_view external_callee(TermId type) const;
    /// A place in the file from which the name is that callee's, or that of the function whose
    /// parameter a type is (`run(0)`): elsewhere it may be another's.
    /// Nothing where that is all of the file, and where nobody kept it.
    std::optional<std::uint32_t> callee_seen_at(TermId type) const;
    /// A foreign type as the path the resolver follows: the base — a type
    /// name (`Repo`) or a callee (`makeRepo()`) — then each member, `m()`
    /// when called, space-separated: `Repo find()`. Empty for any other type, and
    /// for a class itself (`Repo .`) unless `itself`. `base_name` spells that type
    /// where nominal_name() has no answer: a class in a function (declared_at).
    std::string foreign_path(TermId type, bool itself = false, std::string base_name = {}) const;
    /// `Store .` of a value that is the class Store itself, of this file or by a name that it does
    /// not define; else empty. Not of `cls`, which may be a class below.
    std::string class_itself(TermId type) const;
    /// What the path of a foreign type starts at; any other type itself.
    TermId foreign_base(TermId type) const;
    /// The members with no declared type that `type` rests on, which code of another file
    /// may write, comma-separated: `Box.api,.client` (extract::kHeld).
    std::string rests_on(TermId type) const;

    /// The innermost name or member site containing `offset` with a known
    /// type, explained. With the file's `source`, a function is spelled as
    /// its declaration where the style has one (`Store find(String)`).
    std::optional<TypeAt> at(std::uint32_t offset, std::string_view source = {}) const;
    /// `site`'s type for a hover: a function as the declaration of its name.
    std::string render_at(const Site& site, std::string_view source) const;
    /// `declared` sites with a known type, in `[begin, end)`.
    std::vector<TypeHint> hints(std::uint32_t begin, std::uint32_t end) const;
    /// Every site with a known type and its explanation, plus the errors:
    /// the golden format (tests/analysis/types/fixtures).
    std::string dump(std::string_view source) const;

    std::size_t error_count() const noexcept { return solver_.errors().size(); }

    /// Diagnostics in span order: none for a file with a syntax error, an
    /// exhausted budget, or a cancelled job.
    std::span<const TypeDiagnostic> diagnostics() const noexcept { return diagnostics_; }

    std::uint64_t steps() const noexcept { return solver_.steps(); }

private:
    friend std::unique_ptr<FileTypes> infer(const RuleIndex&, TSNode, std::string_view,
                                            const InferOptions&);

    std::vector<Reason> explain(TermId origin) const;
    /// `type` without its null-like members, when one other is left: what a
    /// member read goes to (`Store | undefined`).
    TermId present(TermId type) const;
    /// A type's name as the resolver looks it up; empty when it cannot. A type
    /// of this file in a language that names types by path is spelled from the
    /// root (`::Shop::Store`): a nearer one may have the same name.
    std::string path_name(Sym name) const;
    /// Doubts::rests of `type` and what it is made of.
    std::uint64_t rests(TermId type, int depth) const;

    const TypeRules& rules_;
    TypeStore store_;
    Solver solver_;
    std::vector<Site> sites_;
    std::vector<Implemented> implemented_;
    std::vector<TypeDiagnostic> diagnostics_;
    bool cancelled_ = false;
};

/// Generates and solves `root`'s constraints through `index`, the language's
/// shared rule index (builtin_rule_index). Never throws on input: a construct
/// the rules do not describe is unknown, a pathological file exhausts its
/// budget. Throws InvariantError when `root` is null or no tree of `index`'s
/// grammar, and where rules with doc_types are read with no parse::ParentCache open.
std::unique_ptr<FileTypes> infer(const RuleIndex& index, TSNode root, std::string_view source,
                                 const InferOptions& options = {});

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_INFER_HPP
