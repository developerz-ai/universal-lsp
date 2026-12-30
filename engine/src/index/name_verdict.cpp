#include "index/name_verdict.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/added_definitions.hpp"
#include "index/name_kin.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::names_type;
using analysis::graph::NodeKind;

FileNames::FileNames(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
                     WorkspaceWords& words, std::stop_token stop)
    : snap_(snap), file_(file), text_(text), content_(core::hash128(text)), words_(words),
      stop_(std::move(stop)), files_(snap, file, words.root()) {
    const auto& record = *snap.files()[file];
    language_ = snap.languages().find(record.language());
    if (language_ == nullptr) {
        throw core::InvariantError("indexer::FileNames",
                                   "'" + record.path + "' is indexed as '" +
                                       std::string(record.language()) + "', no language here",
                                   "scan with the snapshot's own languages");
    }
    if (!record.extracted->failure.empty()) {
        unread_ = true;
        return;
    }
    if (content_ == record.content) {
        facts_ = record.extracted->full();
        rows_.assign(facts_->defs.size(), kNoIndex);
        for (const Row row : snap.rows_of_file(file)) {
            rows_[snap.row_def(row)] = row;
        }
    } else {
        extract();
    }
    if (facts_) { // else the time was up
        around_.emplace(facts_->defs);
        titles_ = analysis::extract::titled_tests(*facts_);
    }
}

NameSyntax& FileNames::syntax() {
    if (!syntax_) {
        const auto& record = *snap_.files()[file_];
        syntax_ = std::make_unique<NameSyntax>(
            snap_.read_places(), record.path, *language_, snap_.languages(), text_, content_,
            *facts_, stop_,
            content_ == record.content ? record.extracted->prose() : analysis::extract::ProseMap{});
    }
    return *syntax_;
}

bool FileNames::may_ask(std::uint32_t begin, ParseBudget& budget) {
    paid_ = paid_ || (!syntax().knows(begin) && budget.take(text_.size()));
    return paid_ || syntax().knows(begin);
}

void FileNames::extract() {
    auto extracted =
        analysis::extract::extract_file_facts(*language_, text_,
                                              {.registry = &snap_.languages(),
                                               .stop = stop_,
                                               .scratch = std::pmr::get_default_resource(),
                                               .skip = {}});
    if (!extracted && analysis::parse::TimeLimit::reached()) {
        unread_ = true;
        return;
    }
    if (!extracted) {
        throw core::Cancelled("indexer::FileNames", "stopped while reading a changed file",
                              "none: the request was cancelled");
    }
    facts_ = std::make_shared<const FileFacts>(std::move(extracted.value()));
    rows_.assign(facts_->defs.size(), kNoIndex);
    std::map<std::string, Row> indexed;
    for (const Row row : snap_.rows_of_file(file_)) {
        indexed.emplace(snap_.symbols().key(row).canonical(), row);
    }
    const auto keys = analysis::extract::symbol_keys(snap_.files()[file_]->path, *facts_);
    for (std::size_t d = 0; d < keys.size(); ++d) {
        if (const auto it = indexed.find(keys[d].canonical()); it != indexed.end()) {
            rows_[d] = it->second;
        }
    }
}

std::uint32_t FileNames::node_of(std::uint32_t def) const {
    if (def == kNone) {
        return snap_.file_node(file_);
    }
    return rows_[def] == kNoIndex ? kNoIndex : snap_.row_node(rows_[def]);
}

std::uint32_t FileNames::enclosing(std::uint32_t offset) const {
    return around_ ? around_->at(offset) : kNone; // none: the file was not read
}

void FileNames::chain_references() {
    const auto& refs = facts_->refs;
    next_.assign(refs.size(), kNone);
    for (auto i = static_cast<std::uint32_t>(refs.size()); i-- > 0;) {
        const auto [at, fresh] = first_.try_emplace(facts_->written(i), i);
        if (!fresh) {
            next_[i] = std::exchange(at->second, i);
        }
    }
}

const FileNames::Spelled& FileNames::references(const std::string& name) {
    const auto [it, fresh] = references_.try_emplace(name);
    if (!fresh) {
        return it->second;
    }
    const auto& refs = facts_->refs;
    if (next_.size() != refs.size()) {
        chain_references();
    }
    const auto first = first_.find(name);
    for (auto i = first == first_.end() ? kNone : first->second; i != kNone; i = next_[i]) {
        const auto span = refs.range[i].bytes;
        const auto begin = identifier_in(text_, span, name).begin;
        if (span.begin <= begin && begin < span.end) {
            it->second.at.try_emplace(begin, i);
        }
        it->second.in[refs.enclosing[i]].push_back(i);
    }
    return it->second;
}

std::optional<std::uint32_t> FileNames::reference(const std::string& name, std::uint32_t begin) {
    const auto& at = references(name).at;
    const auto it = at.find(begin);
    return it == at.end() ? std::nullopt : std::optional(it->second);
}

/// `export const { run } = till;` defines `run` and reads the member, or what a module that is
/// loaded there exports: only the syntax tells it from `run` after a comma of another kind.
bool FileNames::may_take_a_member(std::uint32_t begin) const {
    if (speech(language_->id()) != speech("javascript")) {
        return false;
    }
    const auto before = text_.substr(0, begin).find_last_not_of(" \t\r\n");
    return before != std::string_view::npos && (text_[before] == '{' || text_[before] == ',');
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
        return as.find_first_of(" (") != std::string_view::npos || !excludes(as, subject);
    }
    const auto kind = snap_.symbols().kind[rows_[def]];
    return ours && (kind == NodeKind::method || kind == NodeKind::field);
}

/// Whether an object may have the member of definition `row` in place of the subject, or the
/// subject in place of that: by the names of their types alone, what is proven is asked before.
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
    // The body of an enum's constant is a class below the enum.
    const auto of_a_constant = [&](Row each) {
        return enum_around(t, each) != analysis::index::SymbolTable::kNoRow;
    };
    return (other->second != subject.owner || of_a_constant(row) != of_a_constant(ours)) &&
           related(other->second, subject);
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

std::optional<NameVerdict> FileNames::by_reference(const NameSubject& subject, std::uint32_t ref) {
    const auto& refs = facts_->refs;
    if (const auto* call = refs.keyword_owner(ref)) {
        const auto& bound = snap_.files()[file_]->resolved.keyword_targets;
        const bool parameter =
            std::ranges::binary_search(bound, ref, {}, &KeywordTarget::reference);
        if (!subject.member) {
            // A label names a parameter, and nobody writes one in capitals:
            // `override_settings(LIMIT=3)`.
            const bool capitals =
                std::ranges::none_of(subject.name, [](char c) { return c >= 'a' && c <= 'z'; });
            return parameter || !capitals ? NameVerdict::explained : NameVerdict::open;
        }
        // `Limits(run=3)` sets the field of a class that declares no parameter, or one it
        // inherits, and
        // `views.Limits.as_view(run=3)`, `Limits.objects.create(run=3)` one through what
        // the class offers.
        const auto through_ours = [&] {
            auto chain = facts_->str(refs.receiver[*call]);
            while (!chain.empty()) {
                const auto part = last_part(chain);
                if (related(part, subject)) {
                    return true;
                }
                chain.remove_suffix(std::min(part.size() + 1, chain.size()));
            }
            return false;
        };
        const bool ours = *call == kNone || related(facts_->str(refs.name[*call]), subject) ||
                          through_ours() || sets_fields(facts_->str(refs.name[*call]));
        return parameter || !ours ? NameVerdict::explained : NameVerdict::open;
    }
    if (refs.context[ref] == RefContext::import) {
        const bool listed = std::ranges::any_of(subject.nodes, [&](std::uint32_t node) {
            const auto in = snap_.graph().in(node);
            return std::ranges::any_of(in, [&](const QueryEdge& e) {
                return is_dependency(e.kind) && snap_.graph().ref(e.node).file == file_;
            });
        });
        return listed ? std::optional(NameVerdict::known) : std::nullopt;
    }
    const Reach scope = reach_of(subject, ref);
    if (scope.listed) {
        return NameVerdict::known;
    }
    // An annotation that one Python reads as this and another as something else.
    const auto early = subject.member || subject.nested ? std::nullopt : read_early(ref);
    if (early && std::ranges::any_of(early->defs,
                                     [&](const auto& def) { return subject.in_file(def.file); })) {
        return NameVerdict::open;
    }
    if (scope.single && scope.others != 0) {
        return NameVerdict::explained; // proven of this very place
    }
    if (const auto told = elixir_meaning(subject, ref)) {
        return *told == SiteMeaning::other ? NameVerdict::explained : NameVerdict::open;
    }
    if ((scope.along || scope.again) && scope.others == 0 &&
        (refs.receiver[ref].length == 0 || scope.ways <= 1)) {
        return scope.again ? NameVerdict::again : NameVerdict::along;
    }
    // A guess explains nothing: neither the one a type hint made, nor all of those a call may
    // mean by its kind (JavaScript's field may hold the function).
    if (scope.others != 0 && scope.others >= scope.ways) {
        return NameVerdict::explained;
    }
    if (excludes(proven_type(subject, ref), subject)) {
        return NameVerdict::explained;
    }
    return std::nullopt;
}

bool FileNames::out_of_group(const NameSubject& subject, std::uint32_t begin) {
    if (!blocks_) {
        blocks_.emplace(*facts_);
    }
    const auto here = blocks_->at(begin);
    if (blocks_->shared(here)) {
        return false; // a shared example runs with the methods of who includes it
    }
    const auto def = std::ranges::find(rows_, subject.grouped) - rows_.begin();
    if (static_cast<std::size_t>(def) == rows_.size()) {
        return !subject.in_file(file_); // else renamed since it was indexed
    }
    const auto name = facts_->defs.name_range[static_cast<std::size_t>(def)].bytes;
    return !blocks_->within(here, blocks_->at(name.begin));
}

bool FileNames::out_of_scope(const NameSubject& subject, std::uint32_t begin) {
    if (subject.grouped != analysis::index::SymbolTable::kNoRow) {
        return out_of_group(subject, begin);
    }
    const bool quoted = subject.quoted != analysis::index::SymbolTable::kNoRow;
    if (!quoted && subject.enclosing == analysis::index::SymbolTable::kNoRow) {
        return false;
    }
    if (!subject.in_file(file_)) {
        return true;
    }
    const auto def =
        std::ranges::find(rows_, quoted ? subject.quoted : subject.enclosing) - rows_.begin();
    if (static_cast<std::size_t>(def) == rows_.size()) {
        return false; // renamed since it was indexed
    }
    if (quoted) {
        const auto name = facts_->defs.name_range[static_cast<std::size_t>(def)].bytes;
        return facts_->quoted_at(begin) != facts_->quoted_at(name.begin);
    }
    const auto span = facts_->defs.range[static_cast<std::size_t>(def)].bytes;
    return begin < span.begin || begin >= span.end;
}

bool FileNames::out_of_reach(const NameSubject& subject, const Place& place,
                             std::uint32_t begin) const {
    const auto language = place.language == nullptr ? language_->id() : place.language->id();
    if (subject.confined.empty() || !enforces_private(language) ||
        place.kind == Place::Kind::quoted) {
        return false; // JavaScript names what is private in TypeScript, and so may a string
    }
    const auto types = types_around(begin);
    if (std::ranges::find(types, subject.confined) != types.end()) {
        return false;
    }
    // `(cart as any).total`: nobody checks it.
    const auto& bindings = facts_->bindings;
    const auto unchecked = [&](std::string_view value) {
        for (std::uint32_t i = 0; i < bindings.size(); ++i) {
            if (facts_->str(bindings.name[i]) == value && facts_->str(bindings.type[i]) == "any") {
                return true;
            }
        }
        return value == "?";
    };
    return speech(language) != speech("typescript") || place.kind != Place::Kind::member ||
           !unchecked(place.receiver);
}

std::optional<NameVerdict> FileNames::by_facts(const NameSubject& subject, std::uint32_t begin) {
    if (out_of_scope(subject, begin)) {
        return NameVerdict::explained;
    }
    if (apart(subject)) {
        return abroad(subject) ? abroad_by_facts(subject, begin) : std::nullopt;
    }
    if (is_attribute(subject, begin)) {
        return attribute_by_facts(subject, begin);
    }
    if (const auto verdict = by_head(subject, begin)) {
        return verdict;
    }
    if (const auto verdict = by_provided(subject, begin)) {
        return verdict;
    }
    if (const auto verdict = by_definition(subject, begin)) {
        return verdict;
    }
    const auto ref = reference(subject.name, begin);
    return ref ? by_reference(subject, *ref) : std::nullopt;
}

NameVerdict FileNames::by_syntax(const NameSubject& subject, std::uint32_t begin,
                                 std::uint32_t end) {
    if (apart(subject)) {
        return abroad(subject) ? abroad_by_syntax(begin, end) : by_page(subject, begin, end);
    }
    if (is_attribute(subject, begin)) {
        return attribute_by_syntax(begin, end);
    }
    const auto place = syntax().at(begin, end);
    if (const auto verdict = in_markup(subject, place, begin, end)) {
        return *verdict;
    }
    if (out_of_reach(subject, place, begin) || other_labels(subject, begin)) {
        return NameVerdict::explained;
    }
    if (const auto ours = by_use(subject, place, begin, end)) {
        return *ours ? NameVerdict::taken : NameVerdict::explained;
    }
    // `const { run } = m` of `import * as m from './run'` reads `m.run`, and no edge says so.
    const bool pattern = place.kind == Place::Kind::key || place.shorthand;
    if (!subject.member && !subject.nested && pattern && !place.receiver.empty() &&
        proves(subject, {.kind = Place::Kind::member, .receiver = place.receiver}, begin)) {
        return NameVerdict::taken;
    }
    auto verdict = by_place(subject, place, begin, end);
    if (verdict == NameVerdict::open) {
        const auto has = takes(subject, place, begin, end);
        // A path may name a module that is no file: `use shop::till::Open`.
        verdict = has == Has::subject ? NameVerdict::taken
                  : has == Has::another &&
                          (files_are_modules(language_->id()) || links_exactly(language_->id()))
                      ? NameVerdict::explained
                      : NameVerdict::open;
    }
    return verdict == NameVerdict::open && place.kind == Place::Kind::plain &&
                   in_own_body(subject, begin)
               ? NameVerdict::along
               : verdict;
}

std::string FileNames::renamed(const NameSubject& subject, std::uint32_t begin,
                               const std::string& new_name) {
    const auto place = syntax().at(begin, begin + static_cast<std::uint32_t>(subject.name.size()));
    if (!place.shorthand) {
        return new_name;
    }
    // The object keeps its key: `{ run }`, and a pattern that fills a variable of this file,
    // `const { run } = all`, `({ run } = all)`.
    if (!subject.member && (!place.pattern || subject.in_file(file_))) {
        return subject.name + ": " + new_name;
    }
    const bool import = std::ranges::any_of(facts_->imports.range, [&](const auto& range) {
        return range.bytes.begin <= begin && begin < range.bytes.end;
    });
    // An import's binding is renamed wherever it is used; any other variable keeps its name.
    return !subject.member && import ? new_name : new_name + ": " + subject.name;
}

} // namespace ulsp::indexer
