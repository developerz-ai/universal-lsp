// What a type's name says of a member: `till.undock()` where `till` is told to be a `Till`,
// `Till.undock()`, `self.undock()` in its body. It proves that the subject is meant where the name
// is that of its type in this file, and the type has nothing else called so.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"
#include "index/single_refs.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::extract::names_type;
using analysis::extract::RefContext;
using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

/// PHP has a constant `kind`, a property `$kind` and a method `kind()` in one class, and one says
/// nothing of the others.
enum class PhpKind : std::uint8_t { none, constant, property, method };

PhpKind php_kind(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    if (t.language(row) != "php" || t.parent[row] == analysis::index::SymbolTable::kNoRow) {
        return PhpKind::none;
    }
    const auto kind = t.kind[row];
    return kind == NodeKind::constant || kind == NodeKind::enum_member ? PhpKind::constant
           : kind == NodeKind::field                                   ? PhpKind::property
           : kind == NodeKind::method                                  ? PhpKind::method
                                                                       : PhpKind::none;
}

PhpKind php_kind(const IndexSnapshot& snap, const NameSubject& subject) {
    return php_kind(snap, snap.graph().ref(subject.nodes.front()).row);
}

/// Whether `text` writes `path` whole, up to `end`: `Till`, and not that of `lib.Till`.
bool writes(std::string_view text, std::size_t end, std::string_view path) {
    if (end > text.size() || end < path.size() || !text.substr(0, end).ends_with(path)) {
        return false;
    }
    auto before = text.substr(0, end - path.size());
    before = before.substr(0, before.find_last_not_of(":\\") + 1); // `::Till`
    return before.empty() || (before.back() != '.' && !analysis::extract::name_byte(before.back()));
}

} // namespace

/// What the index proves of the type `written` names where this file writes it; `unwritten` where
/// it does not, and where that is guessed.
FileNames::Owner FileNames::owner(const NameSubject& subject, Row own, std::string_view written) {
    const auto [it, fresh] = owners_.try_emplace({own, std::string(written)}, Owner::unwritten);
    if (!fresh || own == kNoIndex || !as_indexed()) {
        return it->second;
    }
    const auto& g = snap_.graph();
    const auto& entity = g.entity(snap_.row_node(own));
    const auto is_own = [&](std::uint32_t node) {
        const Row row = g.ref(node).row;
        const Row type = row == kNoIndex ? kNoIndex : name_owner(snap_, row);
        return type != kNoIndex &&
               (std::ranges::find(entity, snap_.row_node(type)) != entity.end() ||
                SymbolParts::possible(snap_, own, type));
    };
    // A type that all files see is guessed to be the one of that name; one of a library never.
    const auto guessed = [&](std::uint32_t scope) {
        const auto node = node_of(scope);
        return node != kNoIndex && std::ranges::any_of(g.out(node), [&](const QueryEdge& e) {
                   return is_dependency(e.kind) && !certain(e) && is_own(e.node);
               });
    };
    const auto& refs = facts_->refs;
    ProvenOf proven(snap_, file_, subject.owner);
    for (const auto& [begin, ref] : references(subject.owner).at) {
        if (refs.context[ref] == RefContext::import ||
            !writes(text_, begin + subject.owner.size(), written)) {
            continue;
        }
        const auto& nodes = proven.of(ref, refs.enclosing[ref]);
        if (nodes.empty()) {
            const bool untold = it->second == Owner::unwritten && !guessed(refs.enclosing[ref]);
            it->second = untold ? Owner::untold : it->second;
        } else if (std::ranges::all_of(nodes, is_own)) {
            it->second = Owner::the_subjects;
        } else {
            return it->second = Owner::another; // in one function, and who knows in which
        }
    }
    return it->second;
}

bool FileNames::of_its_owner(const NameSubject& subject, std::string_view written,
                             std::uint32_t begin) {
    if (subject.owner.empty()) {
        return false; // the `aborted` of `signal: { aborted: boolean }`: no type has a name there
    }
    const Row own = type_of_member(snap_, snap_.graph().ref(subject.nodes.front()).row);
    const auto told = owner(subject, own, written);
    if (told == Owner::another || !alone_in_its_type(subject)) {
        return false;
    }
    if (told == Owner::the_subjects) {
        return true;
    }
    const auto& t = snap_.symbols();
    const auto sole = [&](bool here) {
        return std::ranges::none_of(snap_.exact(subject.owner), [&](Row other) {
            return other != own && (!here || snap_.row_file(other) == file_) &&
                   t.name(other) == subject.owner && names_type(t.kind[other]) &&
                   speech(t.language(other)) == speech(subject.language) &&
                   (own == kNoIndex || !SymbolParts::possible(snap_, own, other));
        });
    };
    if (written == subject.owner) {
        if (subject.in_file(file_)) {
            return sole(true);
        }
        if (!binding(written, begin).empty()) {
            return from_its_file(subject, written, written, begin);
        }
    }
    // `Till` of a comment, or a guess, which nothing here brings; and `lib.Till`, which is not
    // here.
    const auto root = written.substr(0, written.find_first_of(".:\\"));
    const auto imports = binding(root, begin);
    const auto from_outside = [&](std::uint32_t import) {
        return outside(facts_->str(facts_->imports.spec[import]));
    };
    return told == Owner::unwritten && sole(false) && std::ranges::none_of(imports, from_outside) &&
           (written == subject.owner || !imports.empty() || !outside(root));
}

bool FileNames::alone_in_its_type(const NameSubject& subject) {
    const auto [it, fresh] = alone_.try_emplace(&subject, true);
    if (!fresh) {
        return it->second;
    }
    const Row own = type_of_member(snap_, snap_.graph().ref(subject.nodes.front()).row);
    const auto ours = php_kind(snap_, subject);
    it->second = !inherits_another(subject) &&
                 std::ranges::none_of(subject.namesakes_in(subject.owner), [&](Row other) {
                     // What reads the constant or the property names neither of the other kinds. A
                     // method may be read as a property is, where a framework has it so.
                     if (ours != PhpKind::none && ours != PhpKind::method &&
                         ours != php_kind(snap_, other)) {
                         return false;
                     }
                     const Row its = type_of_member(snap_, other);
                     return own == kNoIndex || its == kNoIndex // each file of Lua has its `M`
                                ? own == its && subject.in_file(snap_.row_file(other))
                                : its == own || SymbolParts::possible(snap_, own, its);
                 });
    return it->second;
}

bool FileNames::of_another_kind(const NameSubject& subject, std::uint32_t ref,
                                std::uint32_t begin) const {
    const auto kind = php_kind(snap_, subject);
    if (kind != PhpKind::constant && kind != PhpKind::property) {
        return false;
    }
    if (facts_->refs.context[ref] == analysis::extract::RefContext::call) {
        return true; // of a method; `new $this->kind()` reads the property
    }
    const auto last = text_.substr(0, begin).find_last_not_of(" \t\r\n");
    const auto before = text_.substr(0, last == std::string_view::npos ? 0 : last + 1);
    return kind == PhpKind::constant ? before.ends_with("->") || before.ends_with('$')
                                     : before.ends_with("::");
}

bool FileNames::inherits_another(const NameSubject& subject) const {
    if (!overloads(subject)) {
        return false;
    }
    const auto& g = snap_.graph();
    std::set<std::uint32_t> overridden;
    for (const auto node : overridden_by(snap_, subject.nodes.front())) {
        overridden.insert(g.canonical(node));
    }
    const auto another = [&](Row row) {
        return analysis::graph::callable(snap_.symbols().kind[row]) &&
               !overridden.contains(g.canonical(snap_.row_node(row)));
    };
    return std::ranges::any_of(built_on(snap_, subject.owner), [&](std::string_view base) {
        return base != subject.owner && std::ranges::any_of(subject.namesakes_in(base), another);
    });
}

bool FileNames::in_its_type(const NameSubject& subject, std::uint32_t begin) {
    const auto types = types_around(begin);
    const bool member =
        subject.member || php_kind(snap_, subject) == PhpKind::constant; // `self::LIMIT`
    if (!member || !subject.in_file(file_) || types.empty() || types.front().empty() ||
        types.front() != subject.owner || !alone_in_its_type(subject)) {
        return false;
    }
    const auto& defs = facts_->defs;
    auto d = enclosing(begin);
    while (defs.parent[d] != kNone && !names_type(defs.kind[d])) {
        d = defs.parent[d];
    }
    const Row row = rows_[d];
    const Row own = type_of_member(snap_, snap_.graph().ref(subject.nodes.front()).row);
    if (row == kNoIndex || own == kNoIndex) {
        return own == kNoIndex; // `function Till:shut()`; else a file that is not what was indexed
    }
    const Row around = names_type(defs.kind[d]) ? row : type_of_member(snap_, row);
    return around != kNoIndex && (around == own || SymbolParts::possible(snap_, own, around));
}

} // namespace ulsp::indexer
