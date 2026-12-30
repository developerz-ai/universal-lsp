#include "lsp/unsaved_uses.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/queries.hpp"
#include "index/name_syntax.hpp"
#include "index/place_verdict.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/members.hpp"
#include "lsp/owners.hpp"
#include "lsp/receivers.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using analysis::extract::UnseenNames;
using How = Spelled::How;

enum class Means : std::uint8_t { it, perhaps, another };

/// Whether neither the type around `def` nor what that is built on, all of it known, has a member
/// that is called `name`.
bool lacks(Owners& owners, std::uint32_t def, std::string_view name) {
    const auto around = Owners::around(owners.here(), def);
    std::vector<Declared> open;
    if (around) {
        open.push_back(*around);
    }
    std::set<std::pair<const FileFacts*, std::uint32_t>> seen;
    while (!open.empty()) {
        const Declared type = std::move(open.back());
        open.pop_back();
        if (!seen.emplace(type.in.facts, type.def).second) {
            continue; // a base twice, or a cycle
        }
        const auto members = owners.members(type);
        if (std::ranges::find(members, name, &Declared::name) != members.end()) {
            return false; // two of the name, or it had been found
        }
        const auto& refs = type.in.facts->refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] != RefContext::inherit || refs.enclosing[r] != type.def) {
                continue;
            }
            auto base = owners.base(type.in, r);
            if (!base) {
                return false; // a library's
            }
            open.push_back(std::move(*base));
        }
    }
    return around.has_value();
}

/// The statements of a document that bind `name`, or all that a module has.
struct Bound {
    bool name = false;
    bool star = false;
    std::vector<std::string_view> from; // the modules that `name` is taken from
};

Bound bound_in(const FileFacts& facts, std::string_view name) {
    Bound out;
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto spec = facts.str(imports.spec[i]);
        out.star = out.star || spec.ends_with('*');
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto bound = facts.str(imports.bound_names[imports.first_bound[i] + k]);
            out.star = out.star || bound == "*" || bound == ".";
            if (bound == name) {
                out.name = true;
                out.from.push_back(spec);
            }
        }
    }
    return out;
}

std::string_view directory(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// What an import calls the file `path` by: `new` for `bay/new.ts`, `bay` for `bay/index.ts`.
std::string module_name(std::string_view path) {
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    const auto stem = file.substr(0, file.find('.'));
    const bool whole = stem == "index" || stem == "__init__" || stem == "mod";
    const auto around = directory(path);
    return std::string(whole ? around.substr(around.rfind('/') + 1) : stem);
}

/// The first name of what a member is called on, `shop` of `shop.till`.
std::string_view first_name(std::string_view receiver) {
    return receiver.substr(0, receiver.find_first_of(".:\\-"));
}

/// What the places of its name may mean of one symbol.
class Uses {
public:
    Uses(Service& service, const Symbol& symbol, const std::stop_token& stop)
        : service_(service), symbol_(symbol), stop_(stop) {
        const FileFacts* facts = nullptr;
        std::uint32_t def = symbol.def;
        if (symbol.view && def != kNone) {
            facts = &symbol.view->facts(stop);
            const auto& path = symbol.view->path();
            const auto hit = path ? service.folders().locate(*path) : std::nullopt;
            path_ = hit ? hit->relative : std::string();
        } else if (symbol.snap && symbol.row != kNoRow) {
            const auto& record = *symbol.snap->files()[symbol.snap->row_file(symbol.row)];
            facts = &record.extracted->facts();
            def = symbol.snap->row_def(symbol.row);
            path_ = record.path;
        }
        if (facts != nullptr) {
            language_ = facts->language;
            member_ = analysis::extract::is_member(*facts, def);
            nested_ = facts->defs.parent[def] != kNone;
            type_ = analysis::extract::names_type(facts->defs.kind[def]);
        }
    }

    const std::string& language() const { return language_; }

    Means at(Asked& ask, const Spelled& place) const {
        const Cursor& cursor = place.cursor;
        if (cursor.kind == Cursor::Kind::definition) {
            return Means::another; // a definition is no use
        }
        if (place.how == How::quoted) {
            const auto type = type_in_a_string(ask, cursor);
            return !type || type->empty() ? Means::perhaps : of(type->front());
        }
        if (member_ && place.shorthand) {
            return Means::perhaps; // of what the braces make, or take apart
        }
        if (place.how == How::key) {
            // `const { run } = require('./run')`
            const bool may = member_ || is_its_file(bound_in(ask.facts, cursor.name).from);
            return may ? Means::perhaps : Means::another;
        }
        if (const auto jump = reaches(ask, cursor, symbol_); jump != Reaches::nothing) {
            return jump == Reaches::another                     ? Means::another
                   : jump == Reaches::among || place.handed_out ? Means::perhaps
                                                                : Means::it;
        }
        if (const auto member = member_meant(ask, cursor)) {
            return of(member->symbol);
        }
        const bool member = place.how == How::member;
        if (type_ && !member) { // the only type of the name, where a file needs no import
            Owners owners(service_, ask.view, ask.ctx, stop_);
            if (const auto type = owners.named(cursor.name, owners.here())) {
                return of(owners.symbol(*type));
            }
        }
        if (const auto taken =
                imported(service_, ask.ctx, *ask.view, cursor, stop_)) { // that nothing here has
            const bool may = std::ranges::any_of(
                *taken, [&](const Symbol& each) { return of(each) == Means::it; });
            return may || from_its_file(ask.facts, cursor) ? Means::perhaps : Means::another;
        }
        const auto receiver = cursor.kind == Cursor::Kind::reference
                                  ? ask.facts.str(ask.facts.refs.receiver[cursor.index])
                                  : std::string_view{};
        const auto& language = ask.facts.language;
        if (own_word(receiver, language) || indexer::base_word(receiver, language)) {
            Owners owners(service_, ask.view, ask.ctx, stop_);
            return lacks(owners, cursor.enclosing, cursor.name) ? Means::another : Means::perhaps;
        }
        return may_mean(ask.facts, ask.ctx.relative, ask.view->language()->rules(), member,
                        receiver, cursor.name)
                   ? Means::perhaps
                   : Means::another;
    }

    /// Whether a name that nothing explains may be the symbol's, in the file `path` with `facts`:
    /// by how it stands there, and by what its language lets a file see.
    bool may_mean(const FileFacts& facts, std::string_view path,
                  const analysis::extract::ExtractionRules& rules, bool member,
                  std::string_view receiver, std::string_view name) const {
        if (member) {
            return member_ || nested_ || bound_in(facts, first_name(receiver)).name;
        }
        const auto& receivers = rules.receivers;
        if (member_) {
            return receivers.implicit_self; // of a base that is not known
        }
        const auto unseen = receivers.unseen_names;
        if (!script(facts.language) && unseen != UnseenNames::es_module &&
            unseen != UnseenNames::module) {
            return true;
        }
        const auto bound = bound_in(facts, name);
        return bound.star || is_its_file(bound.from) || (facts.language == "rust" && bound.name) ||
               (receivers.directory_package && directory(path) == directory(path_));
    }

private:
    Means of(const Symbol& other) const {
        return same_definition(other, symbol_) ? Means::it : Means::another;
    }

    /// One of `modules` is called what the symbol's file is.
    bool is_its_file(const std::vector<std::string_view>& modules) const {
        const auto file = module_name(path_);
        return std::ranges::any_of(modules, [&](std::string_view module) {
            return !file.empty() && indexer::has_word(module, file);
        });
    }

    bool from_its_file(const FileFacts& facts, const Cursor& cursor) const {
        const auto receiver = cursor.kind == Cursor::Kind::reference
                                  ? facts.str(facts.refs.receiver[cursor.index])
                                  : std::string_view{};
        const auto name = receiver.empty() ? std::string_view(cursor.name) : first_name(receiver);
        return symbol_.row == kNoRow && is_its_file(bound_in(facts, name).from);
    }

    Service& service_;
    const Symbol& symbol_;
    std::stop_token stop_;
    std::string language_;
    std::string path_; // of the symbol's file in its folder
    bool member_ = false;
    bool nested_ = false;
    bool type_ = false;
};

} // namespace

std::vector<Site> unsaved_uses(Service& service, Places& places, const Symbol& symbol,
                               const std::stop_token& stop) {
    std::vector<Site> out;
    const auto snap = symbol.snap     ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap || symbol.module != kNone) {
        return out;
    }
    const Uses uses(service, symbol, stop);
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, uses.language())) {
        if (document.file && symbol.row != kNoRow) {
            continue; // the index has a text of it to go by (live_uses)
        }
        Asked ask = asked_of(service, symbol.folder, snap, document, stop);
        for (const Spelled& place : spelled_in(ask, symbol.name)) {
            const auto means = uses.at(ask, place);
            if (means == Means::another) {
                continue;
            }
            const auto& cursor = place.cursor;
            const bool write = cursor.kind == Cursor::Kind::reference &&
                               ask.facts.refs.context[cursor.index] == RefContext::write;
            out.push_back({places.doc(document.view),
                           {cursor.begin, cursor.end},
                           means == Means::it,
                           write,
                           false});
        }
    }
    return out;
}

bool proven_to_mean(const indexer::IndexSnapshot& snap, std::uint32_t file, std::uint32_t around,
                    std::string_view name) {
    const auto node =
        around == kNone ? snap.file_node(file) : snap.row_node(snap.rows_of_file(file)[around]);
    return std::ranges::any_of(snap.graph().out(node), [&](const auto& edge) {
        const auto row = snap.graph().ref(edge.node).row;
        return row != indexer::kNoIndex && indexer::is_dependency(edge.kind) &&
               indexer::certain(edge) && snap.symbols().name(row) == name;
    });
}

std::vector<Site> uses_ahead(Service& service, Places& places, const Symbol& symbol,
                             const std::stop_token& stop) {
    std::vector<Site> out;
    const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
    if (!snap || symbol.row != kNoRow) {
        return out;
    }
    const Uses uses(service, symbol, stop);
    std::set<std::uint32_t> changed;
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, uses.language())) {
        if (document.file) {
            changed.insert(*document.file);
        }
    }
    const auto& languages = snap->languages();
    const auto family = languages.family(uses.language());
    for (std::uint32_t f = 0; f < snap->files().size(); ++f) {
        const auto& record = *snap->files()[f];
        if (record.is_config() || changed.contains(f) ||
            languages.family(record.extracted->summary().language) != family ||
            !analysis::extract::may_have(record.extracted->beside().words, symbol.name)) {
            continue;
        }
        if (stop.stop_requested()) {
            throw core::Cancelled("lsp references", "stopped while files were read",
                                  "none: the request was cancelled");
        }
        const FileFacts& facts = record.extracted->facts();
        const auto* language = languages.find(facts.language);
        if (language == nullptr) {
            continue;
        }
        std::optional<Places::Text> text;
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            const auto receiver = facts.str(facts.refs.receiver[r]);
            if (facts.written(r) != symbol.name || facts.refs.keyword_owner(r) != nullptr ||
                !uses.may_mean(facts, record.path, language->rules(), !receiver.empty(), receiver,
                               symbol.name) ||
                proven_to_mean(*snap, f, facts.refs.enclosing[r], symbol.name)) {
                continue;
            }
            text = text ? text : places.file(*symbol.folder, record.path);
            if (text) {
                out.push_back(
                    {*text,
                     identifier_in(text->locator->text(), facts.refs.range[r].bytes, symbol.name),
                     false, facts.refs.context[r] == RefContext::write, false});
            }
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
