// The class of an association (`belongs_to :bar`, `class_name: "Foo::Bar"`), as Active Record
// finds it (Inheritance.compute_type): by the whole name of the model, not by what is written
// around the call. For `Shop::Order` a `:line` is a `Shop::Order::Line`, a `Shop::Line` or a
// `Line`, the first there is.
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::Mixin;
using extract::RefContext;
using graph::Provenance;

bool RubyLookup::built_on_one(SymRef cls, const std::vector<std::string>& wanted) {
    constexpr int most = 64; // classes: far past a real chain, and a cycle ends
    for (int depth = 0; depth < most; ++depth) {
        std::optional<SymRef> above;
        for (const auto& bases : mixed_into(cls, false)) {
            const auto& there = rec(bases.file);
            for (const auto row : bases.rows) {
                const auto base = there.base(row);
                if (base.mixin != Mixin::none) {
                    continue; // a module
                }
                std::string whole(base.receiver);
                whole.erase(0, whole.starts_with("::") ? 2 : 0);
                whole += whole.empty() ? "" : "::";
                whole += base.name;
                if (std::ranges::find(wanted, whole) != wanted.end()) {
                    return true;
                }
                if (!above) {
                    Lookup from(ws_, bases.file, there.surface(), lookup_.consulted_,
                                lookup_.stems_);
                    above = from.proven_base(row);
                }
            }
        }
        if (!above || rec(above->file).surface().defs.kind[above->def] != DefKind::class_) {
            return false;
        }
        cls = *above;
    }
    return false;
}

Outcome RubyLookup::associated(std::uint32_t ref) {
    const auto& facts = lookup_.facts_;
    const auto enclosing = facts.refs.enclosing[ref];
    const auto owner = lookup_.owner_of(enclosing);
    if (!owner) {
        return {};
    }
    // In a method, `self` is what that is called on.
    const auto& there = rec(owner->file);
    const auto* language = ws_.languages.find("ruby");
    const bool model = language != nullptr && owner->file == lookup_.file_ &&
                       owner->def == enclosing &&
                       there.surface().defs.kind[enclosing] == DefKind::class_ &&
                       built_on_one(*owner, language->spec().associations.models);
    auto path = facts.str(facts.refs.receiver[ref]);
    const bool absolute = path.starts_with("::");
    path.remove_prefix(absolute ? 2 : 0);
    const auto name = facts.str(facts.refs.name[ref]);
    std::vector<std::string> spellings{std::string(name)};
    if (path.empty() && !absolute) {
        if (auto other = ws_.autoload.with_acronyms(name); other != name) {
            spellings.push_back(std::move(other));
        }
    }
    for (const auto& spelling : spellings) {
        lookup_.consult(spelling);
    }
    // Which class has a module's calls, whoever includes it says: its name leads nowhere.
    auto around =
        absolute || !model ? std::string_view{} : ws_.strings.str(there.def_qname[owner->def]);
    for (;;) {
        std::vector<SymRef> found;
        std::string whole;
        for (const auto& spelling : spellings) {
            whole = around;
            for (const std::string_view part : {path, std::string_view(spelling)}) {
                whole += whole.empty() || part.empty() ? "" : "::";
                whole += part;
            }
            const auto qname = ws_.strings.find(whole);
            for (const auto& e :
                 qname ? ws_.names.by_qname(*qname) : std::span<const NameEntry>{}) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && lookup_.reachable(e) &&
                    accepts(RefContext::association, e.kind)) {
                    found.push_back(e.ref);
                }
                if (found.size() > kCandidateCap) {
                    break; // past the cap: no certain answer, and no more to look at
                }
            }
            if (!found.empty()) {
                break;
            }
        }
        if (!found.empty()) {
            prefer_home(whole, found);
            auto o = Outcome::of(std::move(found), Provenance::resolved);
            if (!model || (around.empty() &&
                           library_may_have(whole, absolute ? extract::kNone : enclosing))) {
                o.demote();
            }
            return o;
        }
        if (around.empty()) {
            return Outcome::park();
        }
        const auto cut = around.rfind("::");
        around = cut == std::string_view::npos ? std::string_view{} : around.substr(0, cut);
    }
}

} // namespace ulsp::analysis::resolve
