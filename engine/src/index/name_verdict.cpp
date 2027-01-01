#include "index/name_verdict.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;

FileNames::FileNames(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
                     WorkspaceWords& words, const NameScan& scan)
    : snap_(snap), file_(file), text_(text), content_(core::hash128(text)), words_(words),
      stop_(scan.stop), files_(snap, file, words.root()) {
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
        facts_ = scan.buffer_facts ? scan.buffer_facts(record.path, content_) : nullptr;
        if (facts_ == nullptr) {
            extract();
        }
        if (facts_ != nullptr) {
            rows_ = rows_now(snap_, file_, *facts_);
        }
    }
    if (facts_) { // else the time was up
        around_.emplace(facts_->defs);
        titles_ = analysis::extract::titled_tests(*facts_);
    }
}

FileTables& FileNames::tables() const {
    if (!tables_) {
        tables_ = std::make_unique<FileTables>(*facts_, text_);
    }
    return *tables_;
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
}

std::vector<Row> rows_now(const IndexSnapshot& snap, std::uint32_t file, const FileFacts& facts) {
    std::vector<Row> rows(facts.defs.size(), kNoIndex);
    std::map<std::string, Row> indexed;
    for (const Row row : snap.rows_of_file(file)) {
        indexed.emplace(snap.symbols().key(row).canonical(), row);
    }
    const auto keys = analysis::extract::symbol_keys(snap.files()[file]->path, facts);
    for (std::size_t d = 0; d < keys.size(); ++d) {
        if (const auto it = indexed.find(keys[d].canonical()); it != indexed.end()) {
            rows[d] = it->second;
        }
    }
    return rows;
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
    if (const auto passed = refs.passed(ref); passed && calls_another(snap_, subject, *passed)) {
        return NameVerdict::explained;
    }
    // Its module's name is the one it stands in, and no other says what it is not.
    if (const auto told = subject.given_out ? std::nullopt : elixir_meaning(subject, ref)) {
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
    const auto told = by_type(proven_type(subject, ref), subject);
    return told == ByType::another    ? std::optional(NameVerdict::explained)
           : told == ByType::presumed ? std::optional(NameVerdict::presumed)
                                      : std::nullopt;
}

std::uint32_t FileNames::def_of(Row row) {
    const auto [known, fresh] = defs_of_.try_emplace(row, kNone);
    if (fresh) {
        const auto at = std::ranges::find(rows_, row);
        known->second = at == rows_.end() ? kNone : static_cast<std::uint32_t>(at - rows_.begin());
    }
    return known->second;
}

bool FileNames::out_of_group(const NameSubject& subject, std::uint32_t begin) {
    if (!blocks_) {
        blocks_.emplace(*facts_);
    }
    const auto here = blocks_->at(begin);
    if (blocks_->shared(here)) {
        return false; // a shared example runs with the methods of who includes it
    }
    const auto def = def_of(subject.grouped);
    if (def == kNone) {
        return !subject.in_file(file_); // else renamed since it was indexed
    }
    const auto name = facts_->defs.name_range[def].bytes;
    return !blocks_->within(here, blocks_->at(name.begin));
}

bool FileNames::out_of_scope(const NameSubject& subject, std::uint32_t begin) {
    if (subject.grouped != analysis::index::SymbolTable::kNoRow) {
        return out_of_group(subject, begin);
    }
    constexpr auto none = analysis::index::SymbolTable::kNoRow;
    const bool quoted = subject.quoted != none;
    const bool blocked = subject.blocked != none;
    if (!quoted && !blocked && subject.enclosing == none) {
        return false;
    }
    if (!subject.in_file(file_)) {
        return true;
    }
    const auto def = def_of(quoted    ? subject.quoted
                            : blocked ? subject.blocked
                                      : subject.enclosing);
    if (def == kNone) {
        return false; // renamed since it was indexed
    }
    if (quoted) {
        const auto name = facts_->defs.name_range[def].bytes;
        return facts_->quoted_at(begin) != facts_->quoted_at(name.begin);
    }
    const auto span = blocked ? facts_->block_of(def) : facts_->defs.range[def].bytes;
    return !span.empty() && (begin < span.begin || begin >= span.end);
}

bool FileNames::out_of_reach(const NameSubject& subject, const Place& place,
                             std::uint32_t begin) const {
    const auto language = place.language == nullptr ? language_->id() : place.language->id();
    if (subject.confined.empty() || !enforces_private(language) ||
        place.kind == Place::Kind::quoted) {
        return false; // JavaScript names what is private in TypeScript, and so may a string
    }
    if (language == "kotlin" && place.kind == Place::Kind::label) {
        return false; // `Till(limit = 5)` of a `private val limit`: the parameter is not private
    }
    const auto types = types_around(begin);
    if (std::ranges::find(types, subject.confined) != types.end()) {
        return false;
    }
    // `(cart as any).total`: nobody checks it.
    const auto& bindings = facts_->bindings;
    const auto unchecked = [&](std::string_view value) {
        return value == "?" ||
               std::ranges::any_of(tables().bindings(value), [&](std::uint32_t each) {
                   return facts_->str(bindings.type[each]) == "any";
               });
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
    if (ref && of_another_kind(subject, *ref, begin)) {
        return NameVerdict::explained;
    }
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
    if (place.projected) {
        return subject.name + " = " + new_name;
    }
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
