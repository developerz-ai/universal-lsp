#include "engine/index/symbol_parts.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "index/file_tables.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <span>
#include <utility>

namespace ulsp::indexer {

bool overloads(std::string_view language) {
    constexpr std::array<std::string_view, 9> languages{
        "cpp", "objc", "java", "kotlin", "scala", "csharp", "swift", "solidity", "sql"};
    return std::ranges::find(languages, language) != languages.end();
}

bool one_meaning(std::string_view language) {
    constexpr std::array<std::string_view, 12> languages{"python", "ruby", "php",      "lua",
                                                         "luau",   "dart", "gdscript", "c",
                                                         "go",     "bash", "css",      "scss"};
    return speech(language) == speech("typescript") ||
           std::ranges::find(languages, language) != languages.end();
}

namespace {

using analysis::extract::Defs;
using analysis::extract::KindRole;
using analysis::extract::UnseenNames;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;

/// Each part of such a definition says that it is one, by a word of its language
/// (modifier::partial). Each Android flavour has a Kotlin class of one name, and says nothing.
/// Loads the plugin: asked of two definitions of one full name alone.
bool parts_say_so(const IndexSnapshot& snap, const auto& traits) {
    if (traits.role == KindRole::space ||
        (traits.language == "kotlin" && traits.role != KindRole::callable)) {
        return false;
    }
    const auto* known = snap.languages().find(traits.language);
    return known != nullptr &&
           std::ranges::any_of(known->rules().keywords, [](const auto& keyword) {
               return (keyword.modifiers & modifier::partial) != 0;
           });
}

KindRole role(const SymbolTable& t, Row row) {
    const auto kind = analysis::graph::def_kind(t.kind[row]);
    if (!kind) {
        throw core::InvariantError("indexer::SymbolParts", "a row of the table is no definition",
                                   "put nothing but definitions into the symbol table");
    }
    return analysis::extract::role_of(*kind);
}

/// A type or a module: what others are declared in, and what can be opened again.
bool scope(KindRole role) {
    return role == KindRole::type || role == KindRole::space;
}

/// In a type, a module or the file: a name there has one owner. What a function or a value
/// holds does not (`[{ run() {} }, { run() {} }]`).
bool owned(const SymbolTable& t, Row row) {
    if (const Row up = t.parent[row]; up != SymbolTable::kNoRow) {
        return scope(role(t, up));
    }
    const bool member = t.kind[row] == NodeKind::method || t.kind[row] == NodeKind::field;
    return !member || t.qualified_name(row) != t.name(row);
}

} // namespace

/// What kin() has to know of one definition: worked out once, it is compared with every
/// other of its name.
struct SymbolParts::Traits {
    Traits(const IndexSnapshot& snap, Row row) {
        const auto& t = snap.symbols();
        const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
        const auto def = snap.row_def(row);
        const auto modifiers = facts.defs.modifiers[def];
        language = t.language(row);
        group = speech(language);
        given_to = analysis::extract::given_alone(facts, def);
        role = indexer::role(t, row);
        kind_type = t.kind[row] == NodeKind::type;
        fixed = (modifiers & modifier::static_) != 0;
        conditional = (modifiers & (modifier::conditional | modifier::given)) != 0;
        // `#[cfg(unix)] mod sys { fn far() {} }`: what a module is built under holds for all in it.
        for (auto up = facts.defs.parent[def];
             language == "rust" && !conditional && up != analysis::extract::kNone;
             up = facts.defs.parent[up]) {
            conditional = (facts.defs.modifiers[up] & modifier::conditional) != 0;
        }
        dollar = language == "php" &&
                 (t.kind[row] == NodeKind::field || t.kind[row] == NodeKind::variable);
        internal = facts.defs.visibility[def] == analysis::extract::Visibility::file;
        owned = indexer::owned(t, row);
        part = (modifiers & modifier::partial) != 0;
        overloads = indexer::overloads(language);
        one_meaning = indexer::one_meaning(language);
        if (analysis::extract::named_by_arity(language)) { // nothing of what is no function
            const auto told = analysis::extract::takes_of(facts, def);
            takes = told ? std::optional(told->most) : std::nullopt;
            callback = (modifiers & modifier::abstract_) != 0;
        }
        example = analysis::index::in_document(t, row);
    }

    friend bool operator==(const Traits&, const Traits&) = default;

    /// A type that is declared without its body.
    bool declarable() const {
        return role == KindRole::type && (language == "c" || language == "cpp");
    }

    std::string_view language;
    std::string_view group;    // speech()
    std::string_view given_to; // `kit` of `kit.open = () => 1`, which is no `open` of the file
    KindRole role = KindRole::type;
    bool kind_type = false;
    bool fixed = false; // `static`
    bool conditional = false;
    bool dollar = false;   // PHP's `$kind`, which has nothing to do with the constant `kind`
    bool internal = false; // no other file can name it
    bool owned = false;
    bool part = false; // modifier::partial
    bool overloads = false;
    bool one_meaning = false;
    /// How many arguments an Elixir function takes, with those that have a default. It is part of
    /// the name: the clauses of `open/1` are one function, and `open/2` is another.
    std::optional<unsigned> takes;
    bool callback = false; // `@callback open(..)`: what others define, and no clause of `open/1`
    bool example = false;  // of a document, or of a program quoted in a string
};

namespace {

/// Whether what two definitions define can be one thing.
bool compatible(const auto& a, const auto& b) {
    const auto named = [](KindRole r) { return r != KindRole::section && r != KindRole::route; };
    if (!named(a.role) || !named(b.role) || a.dollar != b.dollar ||
        (!scope(a.role) && !scope(b.role) && a.fixed != b.fixed)) {
        return false;
    }
    // TypeScript merges an interface with a class, a function with a namespace.
    return a.group == speech("typescript") || (a.role == b.role && a.kind_type == b.kind_type);
}

/// Whether one of the two files says the types of what the other has: `till.js` and `till.d.ts`.
bool declares_other(std::string_view one, std::string_view other) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 4> pairs{
        {{".js", ".d.ts"}, {".jsx", ".d.ts"}, {".mjs", ".d.mts"}, {".cjs", ".d.cts"}}};
    const auto says = [](std::string_view code, std::string_view types) {
        return std::ranges::any_of(pairs, [&](const auto& pair) {
            return code.ends_with(pair.first) && types.ends_with(pair.second) &&
                   code.substr(0, code.size() - pair.first.size()) ==
                       types.substr(0, types.size() - pair.second.size());
        });
    };
    return says(one, other) || says(other, one);
}

/// Whether one qualified name means one thing in both files: what the plugin says of a name
/// its file neither declares nor imports.
bool shared(const IndexSnapshot& snap, Row a, Row b, const auto& of_a) {
    const auto& t = snap.symbols();
    if (!scope(of_a.role) && of_a.language != "go" && of_a.group != "css" &&
        t.qualified_name(a) == t.name(a) && !parts_say_so(snap, of_a)) {
        return false; // each script has a `main`
    }
    const auto* known = snap.languages().find(of_a.language);
    if (known == nullptr) {
        return false;
    }
    if (of_a.group == "css") {
        return true; // a page has all its style sheets
    }
    const auto& rules = known->rules().receivers;
    if (rules.directory_package) {
        const auto package = [&](Row row) -> const std::string& {
            return snap.files()[snap.row_file(row)]->extracted->surface().package;
        };
        const auto directory = [&](Row row) {
            const auto path = t.path(row);
            return path.substr(0, path.rfind('/') + 1);
        };
        return package(a) == package(b) &&
               (of_a.language == "go" ? directory(a) == directory(b) : !package(a).empty());
    }
    return rules.unseen_names == UnseenNames::workspace ||
           rules.unseen_names == UnseenNames::namespace_ ||
           (rules.unseen_names == UnseenNames::linker && scope(of_a.role));
}

enum class Kin : std::uint8_t {
    none,
    likely, // may be parts of one symbol
    beside, // are, when one scope of their file has both
};

/// What the index says of two definitions.
Kin kin(const IndexSnapshot& snap, Row a, Row b, const auto& of_a, const auto& of_b) {
    const auto& t = snap.symbols();
    if (a == b || t.qname_sid[a] != t.qname_sid[b] || of_a.group != of_b.group || !of_a.owned ||
        !of_b.owned || !compatible(of_a, of_b)) {
        return Kin::none;
    }
    const bool here = snap.row_file(a) == snap.row_file(b);
    if (!here && of_a.group == speech("typescript") && declares_other(t.path(a), t.path(b))) {
        return Kin::likely; // by whatever way the one hands out what the other declares
    }
    if (of_a.given_to != of_b.given_to || of_a.given_to == analysis::extract::kUndecided) {
        return Kin::none;
    }
    if (here ? of_a.internal != of_b.internal
             : of_a.internal || of_b.internal || !shared(snap, a, b, of_a)) {
        return Kin::none;
    }
    if (of_a.takes && of_b.takes && of_a.takes != of_b.takes) {
        return Kin::none;
    }
    const bool clauses = of_a.takes && of_b.takes && of_a.callback == of_b.callback;
    const bool one_owner = here && t.parent[a] == t.parent[b];
    if (!scope(of_a.role)) {
        // `X::run` of two traits; of one, each is built under its own condition.
        const bool rust_apart = of_a.language == "rust" && !(of_a.conditional && of_b.conditional);
        const auto apart = [&] {
            return of_a.role == KindRole::callable ? !parts_say_so(snap, of_a) : !one_owner;
        };
        if (rust_apart || (of_a.overloads && apart())) {
            return Kin::none;
        }
    }
    if (here && of_a.example) {
        return Kin::none;
    }
    const bool one = scope(of_a.role) || of_a.one_meaning || clauses ||
                     (of_a.overloads && of_a.role != KindRole::callable);
    return one && one_owner ? Kin::beside : Kin::likely;
}

/// SymbolParts::bodiless of each definition of `file`; none once it is another than was
/// indexed.
std::vector<bool> without_body(const IndexSnapshot& snap, const NameScan& scan,
                               std::uint32_t file) {
    const auto& record = *snap.files()[file];
    const FileText held(scan, record.path);
    if (!held.present() || core::hash128(held.view()) != record.content) {
        return {};
    }
    std::vector<bool> out;
    for (const auto& range : record.extracted->surface().defs.range) {
        const auto text =
            held.view().substr(range.bytes.begin, range.bytes.end - range.bytes.begin);
        out.push_back(text.find('{') == std::string_view::npos);
    }
    return out;
}

} // namespace

/// A file as it was indexed, or as an editor has it, and the scope of each definition asked about.
struct SymbolParts::File {
    File(const IndexSnapshot& snap, const NameScan& scan, std::uint32_t file)
        : index(file), text(scan, snap.files()[file]->path) {
        const auto& record = *snap.files()[file];
        const auto* language = snap.languages().find(record.language());
        if (language == nullptr || !text.present()) {
            return;
        }
        const auto content = core::hash128(text.view());
        if (content == record.content) {
            facts = record.extracted->full();
        } else if (text.shown() && scan.buffer_facts) {
            facts = scan.buffer_facts(record.path, content);
            if (facts) {
                rows = rows_now(snap, file, *facts);
            }
        }
        if (facts) {
            syntax.emplace(snap.read_places(), record.path, *language, snap.languages(),
                           text.view(), content, *facts, scan.stop);
        }
    }

    /// Definition `row` in `facts`; kNone: an editor has it no longer.
    std::uint32_t def_of(const IndexSnapshot& snap, Row row) const {
        if (!rows) {
            return snap.row_def(row);
        }
        const auto at = std::ranges::find(*rows, row);
        return at == rows->end() ? analysis::extract::kNone
                                 : static_cast<std::uint32_t>(at - rows->begin());
    }

    std::uint32_t index;
    FileText text;
    std::shared_ptr<const analysis::extract::FileFacts> facts;
    std::optional<std::vector<Row>> rows; // of what an editor has, by definition
    std::optional<NameSyntax> syntax;
    /// By definition, as it was indexed.
    analysis::FlatMap<std::uint32_t, std::optional<SyntaxScope>> scopes;
};

SymbolParts::SymbolParts(const IndexSnapshot& snap, const NameScan& scan)
    : snap_(snap), scan_(scan) {}

SymbolParts::~SymbolParts() = default;

bool SymbolParts::bodiless(Row row) {
    const auto [it, fresh] = bodiless_.try_emplace(snap_.row_file(row));
    if (fresh && !(scan_.expired && scan_.expired())) {
        it->second = without_body(snap_, scan_, it->first);
    }
    return it->second.empty() || it->second[snap_.row_def(row)];
}

const SymbolParts::Traits& SymbolParts::traits(Row row) {
    auto& known = traits_[row];
    if (!known) {
        known = std::make_unique<const Traits>(snap_, row);
    }
    return *known;
}

bool SymbolParts::written_so(Row a, Row b, const Traits& of_a) {
    if (parts_say_so(snap_, of_a)) {
        return of_a.part && traits(b).part;
    }
    // `class Till;` declares what another file defines. Two bodies are two programs' types.
    return !of_a.declarable() || snap_.row_file(a) == snap_.row_file(b) || bodiless(a) ||
           bodiless(b);
}

std::optional<bool> SymbolParts::one_scope(Row a, Row b) {
    const auto file = snap_.row_file(a);
    const auto def_a = snap_.row_def(a);
    const auto def_b = snap_.row_def(b);
    const auto same = [&] {
        const auto& one = file_->scopes.at(def_a);
        const auto& other = file_->scopes.at(def_b);
        return one && other ? std::optional(*one == *other) : std::nullopt;
    };
    if (file_ && file_->index == file) { // before any clock: a thousand ask of a thousand
        if (!file_->syntax) {
            return std::nullopt;
        }
        if (file_->scopes.contains(def_a) && file_->scopes.contains(def_b)) {
            return same();
        }
    }
    if (scan_.expired && scan_.expired()) {
        return std::nullopt;
    }
    const analysis::parse::TimeLimit limit(kNamesTime);
    if (!file_ || file_->index != file) {
        file_ = std::make_unique<File>(snap_, scan_, file);
    }
    File& held = *file_;
    if (!held.syntax) {
        return std::nullopt;
    }
    for (const Row row : {a, b}) {
        if (const auto [it, fresh] = held.scopes.try_emplace(snap_.row_def(row)); fresh) {
            if (const auto def = held.def_of(snap_, row); def != analysis::extract::kNone) {
                const auto at = held.facts->defs.range[def].bytes;
                it->second = held.syntax->scope_of(at.begin, at.end);
            }
        }
    }
    if (analysis::parse::TimeLimit::reached()) {
        held.syntax.reset(); // read half way, it says nothing, and would take as long again
        return std::nullopt;
    }
    return same();
}

bool SymbolParts::as_last(Row row) {
    if (last_ == SymbolTable::kNoRow) {
        return false;
    }
    const auto found = std::ranges::lower_bound(*family_.parts, row, {}, &SymbolPart::row);
    // Proven: of one scope of one file. What else may tell the two apart is their traits,
    // and for a type of C whether it has a body.
    return found != family_.parts->end() && found->row == row && found->proven &&
           traits(row) == traits(last_) &&
           (!traits(row).declarable() || bodiless(row) == bodiless(last_));
}

const SymbolParts::Family& SymbolParts::of(Row row, const NamesakeLists::List& called) {
    if (as_last(row)) {
        return family_;
    }
    const Traits& subject = traits(row);
    // Parts of one symbol have one qualified name. A thousand classes with a `run` have as many.
    const auto alike = called->by_qualified.find(snap_.symbols().qname_sid[row]);
    std::vector<SymbolPart> parts;
    for (const Row other :
         alike == called->by_qualified.end() ? std::span<const Row>{} : std::span(alike->second)) {
        const Kin what = kin(snap_, row, other, subject, traits(other));
        bool part = row == other;
        bool proven = part;
        if (what != Kin::none && written_so(row, other, subject)) {
            const auto together = what == Kin::beside ? one_scope(row, other) : std::nullopt;
            // Two callbacks each have a `class Till` of their own. No block of Ruby's does, nor the
            // `if` around a function of Elixir.
            part = together.value_or(true) || subject.language == "ruby" || subject.takes;
            proven = together.value_or(false);
        }
        if (part) {
            parts.push_back({other, proven});
        }
    }
    last_ = row;
    family_.called = called;
    // Shared, and the parts are left out by who goes through them (NameSubject::namesakes): of
    // thousands of classes with a getter and a setter each would keep all others. But nobody goes
    // through a namespace opened in a thousand files to find nothing else.
    family_.others = {called, &called->all};
    if (parts.size() > 1 && parts.size() * 2 > called->all.size()) {
        std::vector<Namesake> others;
        std::ranges::copy_if(called->all, std::back_inserter(others), [&](const Namesake& other) {
            return !std::ranges::binary_search(parts, other.first, {}, &SymbolPart::row);
        });
        family_.others = std::make_shared<const std::vector<Namesake>>(std::move(others));
    }
    family_.parts = std::make_shared<const std::vector<SymbolPart>>(std::move(parts));
    return family_;
}

bool SymbolParts::possible(const IndexSnapshot& snap, Row a, Row b) {
    const auto& t = snap.symbols();
    if (t.qname_sid[a] != t.qname_sid[b]) {
        return false;
    }
    const Traits one(snap, a);
    const Traits other(snap, b);
    if (one.group == speech("cpp") && one.role == KindRole::callable) {
        return one.role == other.role; // its linker alone puts a declaration and the code together
    }
    return kin(snap, a, b, one, other) != Kin::none &&
           (!parts_say_so(snap, one) || (one.part && other.part));
}

std::vector<std::vector<SymbolPart>> other_parts(const IndexSnapshot& snap,
                                                 std::span<const Row> rows, const NameScan& scan) {
    const auto& t = snap.symbols();
    NamesakeLists lists;
    SymbolParts parts(snap, scan);
    std::vector<std::vector<SymbolPart>> out;
    out.reserve(rows.size());
    for (const Row row : rows) {
        const auto called = lists.of(snap, t.name(row), speech(t.language(row)));
        auto& others = out.emplace_back(*parts.of(row, called).parts);
        const auto entity = snap.graph().entity(snap.row_node(row));
        std::erase_if(others, [&](const SymbolPart& part) {
            return std::ranges::find(entity, snap.row_node(part.row)) != entity.end();
        });
    }
    return out;
}

std::vector<SymbolPart> other_parts(const IndexSnapshot& snap, Row row, const NameScan& scan) {
    return std::move(other_parts(snap, std::array{row}, scan).front());
}

} // namespace ulsp::indexer
