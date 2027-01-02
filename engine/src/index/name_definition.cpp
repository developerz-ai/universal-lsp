// What a definition of the name is to the symbol asked about: itself, one more of it, another that
// an object may have instead of it, or none of its business.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/added_definitions.hpp"
#include "index/name_kin.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;

/// `export const { run } = till;` defines `run` and reads the member, or what a module that is
/// loaded there exports: only the syntax tells it from `run` after a comma of another kind.
bool FileNames::may_take_a_member(std::uint32_t begin) {
    if (speech(language_->id()) != speech("javascript")) {
        return false;
    }
    const auto end = syntax().code_before(begin);
    return end != 0 && (text_[end - 1] == '{' || text_[end - 1] == ',');
}

/// `{ tick() {} }`, `new Source() { void tick() {} }`: a method of an object no type names,
/// which may be given as the type that declares the other of the two. Two of them are neither's.
bool FileNames::of_unnamed_object(const NameSubject& subject, std::uint32_t def) {
    if (!subject.member || rows_[def] == kNoIndex) {
        return false;
    }
    if (!subject.confined.empty() && enforces_private(language_->id())) {
        return false; // no object written out has the type of a class with a private member
    }
    const bool ours = std::ranges::any_of(
        subject.nodes, [&](std::uint32_t node) { return of_any_type(snap_, node); });
    if (of_any_type(snap_, node_of(def))) {
        if (ours) {
            return false;
        }
        const auto as = analysis::extract::untagged(facts_->receiver_of(def));
        return as.find_first_of(" (") != std::string_view::npos ||
               by_type(as, subject) == ByType::open;
    }
    const auto kind = snap_.symbols().kind[rows_[def]];
    return ours && (kind == NodeKind::method || kind == NodeKind::field);
}

/// `attr_reader :total` reads `@total`, which is another definition and goes by the same word:
/// whether `def` is that one for the subject.
bool FileNames::reads_variable(const NameSubject& subject, std::uint32_t def) const {
    const auto name = facts_->str(facts_->defs.name[def]);
    if (language_->id() != "ruby" || !subject.member || !name.starts_with('@') ||
        name.substr(1) != subject.name || rows_[def] == kNoIndex ||
        !related(owner_of(snap_.symbols(), rows_[def]), subject)) {
        return false;
    }
    return std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
        const auto& ref = snap_.graph().ref(node);
        const auto& defs = snap_.files()[ref.file]->extracted->surface().defs;
        const auto at = snap_.row_def(ref.row);
        // The symbol `:total` is all of such a method.
        return defs.name_range[at].bytes.begin - defs.range[at].bytes.begin <= 1;
    });
}

/// Whether an object may have the member of definition `row` in place of the subject, or the
/// subject in place of that: what is proven is asked before.
bool FileNames::given_anew(const NameSubject& subject, Row row) const {
    const auto* other = subject.namesake(row);
    if (!subject.inherited || other == nullptr || other->second.empty()) {
        return false;
    }
    const auto& t = snap_.symbols();
    const Row ours = snap_.graph().ref(subject.nodes.front()).row;
    const auto calls = [&](Row each) { return analysis::graph::callable(t.kind[each]); };
    // `$kind` and the constant `kind` of PHP have nothing to do with each other either.
    if ((fields_are_apart(language_->id()) && calls(row) != calls(ours)) ||
        (language_->id() == "php" && t.kind[row] != t.kind[ours])) {
        return false;
    }
    // In Rust only what a trait has is given anew, whatever the names of two structs are related
    // by.
    const auto of_a_struct = [&](Row each) {
        const Row type = type_of_member(snap_, each);
        return type != kNoIndex && analysis::graph::names_type(t.kind[type]) &&
               t.kind[type] != NodeKind::interface;
    };
    if (language_->id() == "rust" && of_a_struct(row) && of_a_struct(ours)) {
        return false;
    }
    // The body of an enum's constant is a class below the enum.
    const auto of_a_constant = [&](Row each) {
        return enum_around(t, each) != analysis::index::SymbolTable::kNoRow;
    };
    const auto kin_of = [&](Row a, Row b) { // the types are known, not their names alone
        const Row one = type_of_member(snap_, a);
        const Row two = type_of_member(snap_, b);
        return one == kNoIndex || two == kNoIndex || related_rows(snap_, one, two);
    };
    return (other->second != subject.owner || of_a_constant(row) != of_a_constant(ours)) &&
           words_.related(other->second, subject.owner) && kin_of(row, ours);
}

std::optional<NameVerdict> FileNames::by_definition(const NameSubject& subject,
                                                    std::uint32_t begin) {
    if (const auto named = named_at(begin); !named.empty()) {
        const auto d = named.front();
        const auto node = node_of(d);
        if (node != kNoIndex && subject.has_node(node)) {
            return NameVerdict::known;
        }
        if (const auto call = handed_on(d, subject.name, begin)) { // of the cart's `total` too
            return by_reference(subject, *call).value_or(NameVerdict::open);
        }
        if (node == kNoIndex) {
            return NameVerdict::explained;
        }
        if (const auto part = subject.part(rows_[d])) {
            return *part ? NameVerdict::along : NameVerdict::again;
        }
        // `Ref<T&>` is renamed with `Ref`, or neither compiles; an overload is another.
        if (same_template(facts_->str(facts_->defs.qualified_name[d]), subject)) {
            return NameVerdict::open;
        }
        const DefinitionOf here{file_, facts_.get(), d};
        if (is_script(language_->id()) &&
            std::ranges::any_of(subject.parts(), [&](const SymbolPart& part) {
                const auto file = snap_.row_file(part.row);
                const DefinitionOf its{file, &snap_.files()[file]->extracted->surface(),
                                       snap_.row_def(part.row)};
                return adds_to(snap_, words_.root(), here, its) ||
                       adds_to(snap_, words_.root(), its, here);
            })) {
            return NameVerdict::open;
        }
        // Ruby's `def total=(v)`: who writes `till.total = 1` calls it beside `total`.
        if (const auto types = types_around(begin);
            language_->id() == "ruby" && subject.member && !types.empty() &&
            types.front() == subject.owner &&
            facts_->str(facts_->defs.name[d]) == subject.name + "=") {
            return NameVerdict::open;
        }
        if (reads_variable(subject, d)) {
            return NameVerdict::open;
        }
        // An override answers for the method it overrides, and the other way round, and every
        // answer tells of a proven one by its edge. Not every language's are edges.
        bool guessed = false;
        const auto overrides = [&](std::uint32_t from, auto&& to) {
            return std::ranges::any_of(snap_.graph().out(from), [&](const QueryEdge& e) {
                const bool one = e.kind == EdgeKind::overrides && to(e.node);
                guessed = guessed || (one && !certain(e));
                return one && certain(e);
            });
        };
        const bool proven =
            overrides(node, [&](std::uint32_t to) { return subject.has_node(to); }) ||
            std::ranges::any_of(subject.nodes, [&](std::uint32_t from) {
                return overrides(from, [&](std::uint32_t to) { return to == node; });
            });
        if (proven) {
            return NameVerdict::explained;
        }
        const bool linked = guessed || given_anew(subject, rows_[d]);
        // The method in `class Till { shut() {} }` stands behind a `{` too.
        const auto kind = facts_->defs.kind[d];
        if (!linked && (kind == DefKind::constant || kind == DefKind::variable) &&
            may_take_a_member(begin)) {
            return std::nullopt;
        }
        return linked || of_unnamed_object(subject, d) ? NameVerdict::open : NameVerdict::explained;
    }
    return parameters_at(begin).empty() ? std::nullopt : std::optional(NameVerdict::explained);
}

} // namespace ulsp::indexer
