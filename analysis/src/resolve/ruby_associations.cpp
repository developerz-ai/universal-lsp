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
    std::vector<SymRef> open{cls};
    for (int asked = 0; !open.empty(); ++asked) {
        cls = open.back();
        open.pop_back();
        if (asked == most || rec(cls.file).surface().defs.kind[cls.def] != DefKind::class_) {
            return false;
        }
        const auto above = superclass(cls, wanted);
        if (!above.wanted && above.classes.empty()) {
            return false;
        }
        if (!above.wanted) {
            open.insert(open.end(), above.classes.begin(), above.classes.end());
        }
    }
    return true;
}

RubyLookup::Above RubyLookup::superclass(SymRef cls, const std::vector<std::string>& wanted) {
    const auto in = [&](std::string_view name) {
        return std::ranges::find(wanted, name) != wanted.end();
    };
    // `ActionMailer::Base` is Rails' wherever it is; `ApplicationMailer` an application's own,
    // which says itself what it is built on.
    const auto librarys = [&](std::string_view name) {
        return name.find("::") != std::string_view::npos && in(name);
    };
    Above out;
    for (const auto& bases : mixed_into(cls, false)) {
        const auto& there = rec(bases.file);
        for (const auto row : bases.rows) {
            const auto base = there.base(row);
            if (base.mixin != Mixin::none) {
                continue; // a module
            }
            Lookup from(ws_, bases.file, there.surface(), lookup_.consulted_, lookup_.stems_);
            if (const auto known = from.proven_base(row)) {
                out.wanted = librarys(ws_.strings.str(rec(known->file).def_qname[known->def]));
                if (out.classes.empty()) {
                    out.classes.push_back(*known);
                }
            } else {
                std::string whole(base.receiver);
                const bool rooted = whole.starts_with("::"); // nothing nearer is meant
                whole.erase(0, rooted ? 2 : 0);
                whole += whole.empty() ? "" : "::";
                whole += base.name;
                if (!in(whole)) {
                    continue;
                }
                lookup_.consult(base.name);
                auto here =
                    called(whole, rooted ? std::string_view{}
                                         : ws_.strings.str(there.def_qname[base.enclosing]));
                out.wanted = here && (here->empty() || librarys(whole));
                if (here && out.classes.empty()) {
                    out.classes = std::move(*here);
                }
            }
            if (out.wanted) {
                return out;
            }
        }
    }
    return out;
}

std::optional<std::vector<SymRef>> RubyLookup::called(const std::string& whole,
                                                      std::string_view inside) {
    std::vector<SymRef> classes;
    for (;;) {
        const auto cut = inside.rfind("::");
        inside = cut == std::string_view::npos ? std::string_view{} : inside.substr(0, cut);
        const auto qname =
            ws_.strings.find(inside.empty() ? whole : std::string(inside) + "::" + whole);
        for (const auto& e : qname ? ws_.names.by_qname(*qname) : std::span<const NameEntry>{}) {
            ++ws_.candidates_examined;
            if (e.family != self_.family) {
                continue;
            }
            if (!inside.empty() || e.kind != DefKind::class_ || classes.size() > kCandidateCap) {
                return std::nullopt;
            }
            classes.push_back(e.ref);
        }
        if (inside.empty()) {
            return in_own_order(ws_, std::move(classes));
        }
    }
}

Outcome RubyLookup::associated(std::uint32_t ref) {
    const auto& facts = lookup_.facts_;
    const auto enclosing = facts.refs.enclosing[ref];
    // `factory :till`, a titled part that makes something: a Till of the top level.
    const bool factory = enclosing != extract::kNone &&
                         facts.defs.kind[enclosing] == DefKind::section &&
                         facts.defs.type[enclosing].length != 0;
    const auto owner = lookup_.owner_of(enclosing);
    if (!owner && !factory) {
        return {};
    }
    // In a method, `self` is what that is called on.
    const auto& there = rec(factory ? lookup_.file_ : owner->file);
    const auto* language = ws_.languages.find("ruby");
    const bool model = !factory && language != nullptr && owner->file == lookup_.file_ &&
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
            if ((!model && !factory) ||
                (around.empty() &&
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

std::optional<TypeIn> RubyLookup::associated_type(const TypeIn& in, std::string_view name) {
    const auto& refs = lookup_.facts_.refs;
    auto proven = Provenance::resolved;
    const auto cls = lookup_.type_named(in.type, in.enclosing, proven);
    if (!cls || cls->file != lookup_.file_ || proven != Provenance::resolved) {
        return std::nullopt;
    }
    if (!named_) {
        named_.emplace();
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] == RefContext::association && refs.receiver_type[r].length != 0) {
                named_->push_back(r);
            }
        }
    }
    std::optional<SymRef> held;
    for (const auto r : *named_) {
        if (refs.enclosing[r] != cls->def || lookup_.facts_.str(refs.receiver_type[r]) != name) {
            continue;
        }
        const auto o = associated(r);
        if (!o.definition() || (held && *held != o.targets.front())) {
            return std::nullopt; // not told, or said twice of two classes
        }
        held = o.definition();
    }
    if (!held) {
        return std::nullopt;
    }
    const auto& defs = rec(held->file).surface().defs;
    return TypeIn{.type = rec(held->file).surface().str(defs.name[held->def]),
                  .file = held->file,
                  .enclosing = defs.parent[held->def]};
}

} // namespace ulsp::analysis::resolve
