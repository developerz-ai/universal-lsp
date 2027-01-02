// The rules that read a type: whether a value of it can have the subject as a member.
// "No" is an answer an agent deletes code on, so it takes a type that is known all the
// way: a wrapper (`Arc<Cart>`), a type parameter, an alias, or a base this workspace does
// not have leaves it open. And where a type's own name stands for its members.
#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/callers.hpp"
#include "index/base_names.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::extract::names_type;
using analysis::extract::RefContext;
using analysis::extract::TypeVia;
using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

constexpr std::string_view space = " \t\r\n";

/// Every identifier of a type as written: `Map<K, shop.Cart>` -> Map, K, shop, Cart.
template <class Fn>
bool any_word(std::string_view type, Fn&& fn) {
    for (std::size_t i = 0; i < type.size();) {
        if (!name_byte(type[i])) {
            ++i;
            continue;
        }
        const std::size_t begin = i;
        while (i < type.size() && name_byte(type[i])) {
            ++i;
        }
        if (fn(type.substr(begin, i - begin))) {
            return true;
        }
    }
    return false;
}

/// The name a type is of: `*shop.Cart<T>` -> `Cart`.
std::string_view head(std::string_view type) {
    const auto begin = type.find_first_not_of("*& \t");
    type = begin == std::string_view::npos ? std::string_view{} : type.substr(begin);
    for (const std::string_view word : {"mut ", "dyn ", "impl ", "const "}) {
        if (type.starts_with(word)) {
            type.remove_prefix(word.size());
        }
    }
    return last_part(type.substr(0, type.find_first_of("<[( |?")));
}

/// What stands before the word at `at`, blanks skipped: `<` of `<T>`, or its last word.
std::string_view before(std::string_view text, std::size_t at) {
    const auto last = at == 0 ? std::string_view::npos : text.find_last_not_of(space, at - 1);
    if (last == std::string_view::npos) {
        return {};
    }
    std::size_t begin = last;
    while (name_byte(text[last]) && begin > 0 && name_byte(text[begin - 1])) {
        --begin;
    }
    return text.substr(begin, last + 1 - begin);
}

/// `fn(rest, at)` for each place `text` has the word `name`: what follows it, blanks
/// skipped, and where it stands.
template <class Fn>
bool any_place(std::string_view text, std::string_view name, Fn&& fn) {
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const auto end = at + name.size();
        if ((at > 0 && name_byte(text[at - 1])) || (end < text.size() && name_byte(text[end]))) {
            continue;
        }
        const auto next = text.find_first_not_of(space, end);
        if (fn(next == std::string_view::npos ? std::string_view{} : text.substr(next), at)) {
            return true;
        }
    }
    return false;
}

/// The type arguments `rest` opens with: `<Cart>`, `[str, Cart]`; "" for none.
std::string_view arguments(std::string_view rest) {
    constexpr std::size_t longest = 256;
    if (rest.empty() || (rest.front() != '<' && rest.front() != '[')) {
        return {};
    }
    int depth = 0;
    for (std::size_t i = 0; i < std::min(rest.size(), longest); ++i) {
        depth += rest[i] == '<' || rest[i] == '[' ? 1 : 0;
        depth -= rest[i] == '>' || rest[i] == ']' ? 1 : 0;
        if (depth == 0) {
            return rest.substr(0, i);
        }
        if (rest[i] == ';' || rest[i] == '{') {
            break; // a comparison
        }
    }
    return {};
}

/// `typedef`, `type Props = ...`: another name. Go's `type ID int` is a type of its own.
bool alias_kind(NodeKind kind, std::string_view language) {
    return kind == NodeKind::type && language != "go";
}

/// Whether `type` says nothing of a value whose member is written, for that was found out some
/// other way: by a check above it, or as it runs. Java has neither: `t.dock()` of an `Object t` is
/// no `dock` of ours, and C# asks `t is Till till` for a name of its own.
bool holds_any(std::string_view type, std::string_view language) {
    static constexpr auto kNames =
        std::to_array<std::pair<std::string_view, std::string_view>>({{"csharp", "dynamic"},
                                                                      {"dart", "Object"},
                                                                      {"dart", "dynamic"},
                                                                      {"kotlin", "Any"},
                                                                      {"luau", "any"},
                                                                      {"luau", "unknown"},
                                                                      {"php", "mixed"},
                                                                      {"php", "object"},
                                                                      {"python", "Any"},
                                                                      {"python", "object"},
                                                                      {"swift", "AnyObject"},
                                                                      {"typescript", "Object"},
                                                                      {"typescript", "any"},
                                                                      {"typescript", "object"},
                                                                      {"typescript", "unknown"}});
    const auto spoken = is_script(language) ? "typescript" : language;
    return std::ranges::find(kNames, std::pair(spoken, type)) != kNames.end();
}

/// `ReturnType<typeof make>`, `Partial<Props>`: TypeScript works the type out of another one, and
/// the name says nothing of what its values have.
bool worked_out(std::string_view type, std::string_view language) {
    static constexpr auto kNames = std::to_array<std::string_view>(
        {"Awaited", "Exclude", "Extract", "InstanceType", "NoInfer", "NonNullable", "Omit",
         "Partial", "Pick", "Readonly", "Record", "Required", "ReturnType", "ThisType"});
    return speech(language) == speech("typescript") &&
           std::ranges::find(kNames, type) != kNames.end();
}

/// Whether nothing is built on `type`, one of the language: only a value of it has its extensions.
bool stands_alone(std::string_view type, std::string_view language) {
    static constexpr auto kNames = std::to_array<std::string_view>(
        {"Array", "Bool", "Character", "Data", "Date", "Dictionary", "Double", "Float", "Int",
         "Set", "String", "Substring", "UInt", "URL", "UUID"});
    return language == "swift" && std::ranges::find(kNames, type) != kNames.end();
}

/// Where each name before the one at `at` begins, the nearest first: `Gate`, then `ns` of
/// `ns::Gate<T>::run`.
std::vector<std::size_t> scopes_before(std::string_view text, std::size_t at) {
    std::vector<std::size_t> out;
    const auto trim = [&] { return text.substr(0, at).find_last_not_of(space) + 1; };
    for (;;) {
        at = trim();
        const auto head = text.substr(0, at);
        const std::size_t accessor = head.ends_with("::") ? 2 : head.ends_with('.') ? 1 : 0;
        if (accessor == 0) {
            return out;
        }
        at -= accessor;
        at = trim();
        at = template_part(text.substr(0, at)).size();
        const auto end = at;
        while (at > 0 && name_byte(text[at - 1])) {
            --at;
        }
        if (at == end) {
            return out; // `::run`
        }
        out.push_back(at);
    }
}

} // namespace

std::optional<NameVerdict> FileNames::by_head(const NameSubject& subject, std::uint32_t begin) {
    if (!subject.type) {
        return std::nullopt;
    }
    constexpr Row none = analysis::index::SymbolTable::kNoRow;
    const auto& t = snap_.symbols();
    const auto& defs = facts_->defs;
    const auto of = [&](Row type) {
        if (subject.has_node(snap_.row_node(type))) {
            return NameVerdict::along;
        }
        if (const auto part = subject.part(type)) {
            return *part ? NameVerdict::along : NameVerdict::again;
        }
        // `Ref<T&>::Ref` is renamed with `Ref`, or neither compiles.
        return same_template(t.qualified_name(type), subject) ? NameVerdict::open
                                                              : NameVerdict::explained;
    };
    for (const auto d : heads_at(begin)) {
        const auto name = defs.name_range[d].bytes;
        const auto said = facts_->str(defs.name[d]);
        if (!text_.substr(0, name.end).ends_with(said)) {
            continue;
        }
        // A definition newer than the index is still in the type its text is in.
        const auto up = defs.parent[d];
        Row type = rows_[d] != kNoIndex ? member_of(snap_, rows_[d])
                   : up != kNone        ? rows_[up]
                                        : none;
        const auto last = name.end - said.size();
        if (begin >= last) {
            const auto plain = said.substr(said.starts_with('~') ? 1 : 0);
            const bool makes = type != none && plain == subject.name && plain == t.name(type) &&
                               language_->constructs(plain, plain);
            return makes ? std::optional(of(type)) : std::nullopt;
        }
        for (const auto scope : scopes_before(text_, last)) {
            if (scope == begin) {
                return type != none          ? std::optional(of(type))
                       : begin >= name.begin ? std::optional(NameVerdict::open)
                                             : std::nullopt;
            }
            type = type == none ? none : t.parent[type];
        }
    }
    return std::nullopt;
}

bool FileNames::ours(const NameSubject& subject, Row row) const {
    return row != kNoIndex &&
           (subject.has_node(snap_.row_node(row)) || subject.part(row).value_or(false));
}

bool FileNames::in_own_body(const NameSubject& subject, std::uint32_t begin) const {
    if (!subject.type || !language_->constructs(subject.name, subject.name)) {
        return false;
    }
    const auto& defs = facts_->defs;
    for (auto d = enclosing(begin); d != kNone; d = defs.parent[d]) {
        const Row row = rows_[d];
        if (names_type(defs.kind[d])) {
            return ours(subject, row);
        }
        if (defs.parent[d] == kNone && row != kNoIndex && begin >= defs.name_range[d].bytes.end) {
            return ours(subject, member_of(snap_, row));
        }
    }
    return false;
}

bool type_parameter(std::string_view text, std::string_view name) {
    if (name.size() == 1) {
        return true;
    }
    return any_place(text, name, [&](std::string_view rest, std::size_t at) {
        const auto previous = before(text, at);
        const auto in_list = [](std::string_view word) { return word == "<" || word == ","; };
        const bool listed = in_list(previous) || previous == "[" || previous == "where";
        // `template <class T>`; `class T:` alone declares a class, Python's.
        const bool of_template =
            previous == "typename" ||
            (previous == "class" &&
             in_list(before(text, static_cast<std::size_t>(previous.data() - text.data()))));
        return (listed && rest.starts_with(':') && !rest.starts_with("::")) ||
               rest.starts_with("extends ") || rest.starts_with("super ") || of_template ||
               (previous == "[" && !rest.empty() && name_byte(rest.front())) ||
               (rest.starts_with('=') &&
                rest.substr(1, 24).find("TypeVar(") != std::string_view::npos);
    });
}

std::string_view FileNames::receiver_type(std::uint32_t ref) const {
    const auto& refs = facts_->refs;
    const auto type = analysis::extract::held(facts_->str(refs.receiver_type[ref])).type;
    // A callee's name or a path through other files' types says no type's name.
    // Nor does a function's own type say one another place could mean.
    // And Kotlin's `with(till) { }` says the till's, on which nothing is called.
    const bool given = language_->id() == "kotlin" && refs.receiver[ref].length == 0;
    return refs.receiver_via[ref] == TypeVia::type && type != analysis::extract::kUndecided &&
                   !given && !type.starts_with(analysis::extract::kLocalType)
               ? analysis::extract::untagged(type)
               : std::string_view{};
}

std::string_view FileNames::proven_type(const NameSubject& subject, std::uint32_t ref) {
    const auto& refs = facts_->refs;
    const auto written = analysis::extract::held(facts_->str(refs.receiver_type[ref]));
    // Whether other code may write what the type rests on, the resolver knows: no edge of this
    // scope is certain then, but one that another way to write the name has.
    const Reach scope = reach_of(subject, ref);
    const bool guessed = !written.members.empty() &&
                         (scope.unsure || scope.proven < std::max<std::size_t>(scope.ways, 1));
    return guessed ? std::string_view{} : receiver_type(ref);
}

namespace {

/// Whether this workspace has a type `name` in the subject's language.
bool of_ours(const IndexSnapshot& snap, std::string_view name, const NameSubject& subject) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(snap.exact(name), [&](Row row) {
        return t.name(row) == name && names_type(t.kind[row]) &&
               speech(t.language(row)) == speech(subject.language);
    });
}

/// Whether type `name`, one of this workspace, or a base of it has another member of the subject's
/// name.
bool gives_one(const IndexSnapshot& snap, std::string_view name, const NameSubject& subject) {
    return std::ranges::any_of(built_on(snap, name, subject.language),
                               [&](std::string_view each) { return subject.namesake_in(each); });
}

/// Whether a base of it is not here, and may have whatever there is.
bool built_on_unseen(const IndexSnapshot& snap, std::string_view name, const NameSubject& subject) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(built_on(snap, name, subject.language), [&](std::string_view each) {
        return std::ranges::any_of(snap.exact(each), [&](Row row) {
            return t.name(row) == each && names_type(t.kind[row]) &&
                   snap.base_names().open_ended(snap, snap.row_node(row));
        });
    });
}

} // namespace

std::optional<std::string_view> FileNames::written_on(const NameSubject& subject) const {
    const auto& t = snap_.symbols();
    const Row row = snap_.graph().ref(subject.nodes.front()).row;
    if ((t.flags[row] & analysis::index::symbol_flags::extension) != 0) {
        const auto& facts = snap_.files()[snap_.row_file(row)]->extracted->surface();
        return last_part(facts.receiver_of(snap_.row_def(row)));
    }
    return subject.language == "swift" && subject.member && !of_ours(snap_, subject.owner, subject)
               ? std::optional<std::string_view>(subject.owner)
               : std::nullopt;
}

/// Whether one of the types is a base of the other, or they are one: `type` as this file writes it.
/// By their names, and where those say so by what the index proves that the file means.
bool FileNames::related(std::string_view type, const NameSubject& subject) const {
    if (!words_.related(type, subject.owner)) {
        return false;
    }
    const Row own = type_of_member(snap_, snap_.graph().ref(subject.nodes.front()).row);
    if (own == kNoIndex || !as_indexed() || snap_.symbols().name(own) != subject.owner) {
        return true;
    }
    if (!types_) {
        types_.emplace(snap_, file_, *facts_);
    }
    return types_->related(type, own).value_or(true);
}

bool FileNames::overloads(const NameSubject& subject) const {
    constexpr std::array<std::string_view, 5> overloading{"java", "kotlin", "csharp", "swift",
                                                          "cpp"};
    return subject.member &&
           std::ranges::find(overloading, subject.language) != overloading.end() &&
           analysis::graph::callable(
               snap_.symbols().kind[snap_.graph().ref(subject.nodes.front()).row]);
}

bool FileNames::beside_its_own(std::string_view type, const NameSubject& subject) const {
    return overloads(subject) && is_built_on(snap_, type, subject.owner, subject.language);
}

bool FileNames::companion(std::string_view name) const {
    return language_->id() == "kotlin" &&
           (name == "Companion" || any_place(text_, name, [&](std::string_view, std::size_t at) {
                return text_.substr(0, at).ends_with("companion object ");
            }));
}

/// Whether `base`, no type of this workspace, may be what the subject's owner is made
/// from. A base of a base from outside cannot be told, but in Rust there is none.
bool FileNames::inherits_outside(std::string_view base, const NameSubject& subject) const {
    const auto& t = snap_.symbols();
    const auto known = [&](std::string_view name) {
        return std::ranges::any_of(snap_.exact(name), [&](Row row) {
            return t.name(row) == name && names_type(t.kind[row]);
        });
    };
    std::vector<std::string_view> owners{subject.owner};
    for (std::size_t i = 0; i < owners.size() && i < 64; ++i) {
        for (const Row row : snap_.exact(owners[i])) {
            if (t.name(row) == owners[i] && alias_kind(t.kind[row], subject.language)) {
                return true; // `type Props = Partial<{ run: string }>`
            }
            if (t.name(row) != owners[i] || !names_type(t.kind[row])) {
                continue;
            }
            const auto& facts = snap_.files()[snap_.row_file(row)]->extracted->facts();
            for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
                if (facts.refs.context[r] != RefContext::inherit ||
                    facts.refs.enclosing[r] != snap_.row_def(row)) {
                    continue;
                }
                const auto name = last_part(facts.str(facts.refs.name[r]));
                if (name == base || (!known(name) && subject.language != "rust")) {
                    return true;
                }
                if (std::ranges::find(owners, name) == owners.end()) {
                    owners.push_back(name);
                }
            }
        }
    }
    return false;
}

bool FileNames::same_template(std::string_view qualified, const NameSubject& subject) const {
    const auto part = template_part(qualified);
    const auto ours = template_part(subject.qualified);
    if (part == ours) {
        return qualified != subject.qualified;
    }
    // A specialization stands in the scope of its template. Where the index has none
    // there, a macro hid the scope (`LIB_BEGIN_NAMESPACE`).
    const auto astray = [&](std::string_view whole, std::string_view scope) {
        return whole != scope && std::ranges::none_of(subject.namesakes(), [&](const auto& n) {
                   return snap_.symbols().qualified_name(n.first) == scope;
               });
    };
    return last_part(part) == last_part(ours) &&
           (astray(qualified, part) || astray(subject.qualified, ours));
}

ByType FileNames::by_type(std::string_view written, const NameSubject& subject) {
    const auto type = head(written);
    // No owner: a module's method, or one of a class without a name. What includes the
    // one and what the other is made from is not recorded as its type.
    if (type.empty() || !subject.member || subject.owner.empty()) {
        return ByType::open;
    }
    const auto [it, fresh] = typed_.try_emplace({&subject, std::string(written)}, ByType::open);
    if (!fresh) {
        return it->second;
    }
    const auto& t = snap_.symbols();
    // An extension is a member of what it is written on, and of what is built on that: where it is
    // of another workspace, nothing here says of a type from outside that it is not.
    const auto on = written_on(subject);
    const bool foreign =
        on && !stands_alone(*on, subject.language) && !of_ours(snap_, *on, subject);
    const auto may_be = [&](std::string_view word) {
        return (on ? words_.related(word, *on) : related(word, subject)) ||
               tables().may_be_parameter(word);
    };
    if (any_word(written, may_be)) {
        return ByType::open;
    }
    bool workspace = false;
    for (const Row row : snap_.exact(type)) {
        if (t.name(row) != type || speech(t.language(row)) != speech(subject.language)) {
            continue;
        }
        const auto kind = t.kind[row];
        const bool alias = alias_kind(kind, subject.language);
        // An interface is what has its members, whatever says so (Go, TypeScript).
        const bool structural =
            kind == NodeKind::interface &&
            (subject.language == "go" || speech(subject.language) == speech("typescript"));
        if (alias || structural) {
            return ByType::open;
        }
        workspace = workspace || names_type(kind);
    }
    if (companion(type)) {
        return ByType::open;
    }
    const auto rows = binding(type);
    const bool brought = std::ranges::any_of(
        rows, [&](std::uint32_t row) { return !outside(facts_->str(facts_->imports.spec[row])); });
    if (workspace && (rows.empty() || brought)) {
        // A type of ours, and not related. Where neither it nor a base of it has such a member the
        // value is taken for something else there: `if (door is Till) door.open()`.
        const bool own = gives_one(snap_, type, subject);
        const bool unseen = !own && built_on_unseen(snap_, type, subject);
        it->second = !own && foreign && (unseen || on->empty()) ? ByType::open
                     : own || unseen                            ? ByType::another
                                                                : ByType::presumed;
        return it->second;
    }
    const bool another = !foreign && !holds_any(type, language_->id()) && !brought &&
                         !worked_out(type, language_->id()) && !inherits_outside(type, subject) &&
                         !any_place(text_, type, [&](std::string_view rest, std::size_t) {
                             return any_word(arguments(rest), may_be);
                         });
    it->second = another ? ByType::another : ByType::open;
    return it->second;
}

} // namespace ulsp::indexer
