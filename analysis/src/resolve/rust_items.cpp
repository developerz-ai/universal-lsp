// What a name is among the items of one Rust module: what is declared there, what its `use`s
// bind and what its globs show.
#include "analysis/extract/rust_macro_names.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_query.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;
using extract::Visibility;

/// What a path goes on from: `module::f`, `Enum::Variant`, `Type::new`.
bool goes_on(DefKind kind) {
    return accepts(RefContext::type, kind);
}

} // namespace

RustSees RustPaths::Query::seen(Visibility visibility, const Asker& asker) {
    if (visibility == Visibility::public_) {
        return RustSees::yes;
    }
    if (asker.glob && visibility != Visibility::internal) {
        return asker.inside;
    }
    return asker.crate == RustSees::no ? RustSees::no : RustSees::yes;
}

void RustPaths::Query::note(RustHands built, RustFound& out) {
    out.absent = out.absent || built != RustHands::on;
    out.doubt = out.doubt || built == RustHands::unknown;
}

RustFound RustPaths::Query::declared(const RustSpace& in, std::string_view name, RustNeed need,
                                     const Asker& asker) {
    RustFound out;
    const auto& record = rec(in.file);
    const auto& facts = record.surface();
    if (!need) {
        trace_->stems.insert(ws_.strings.intern(name));
    }
    const auto sid = ws_.strings.find(rust_joined(in.inner, name));
    const auto rows = sid ? record.rust_qualified.find(*sid) : std::span<const std::uint32_t>{};
    // The file of `mod name;`, or of no `mod` at all (a crate may be meant); never
    // that of a `mod name { ... }` alone, beside which a file of its name is stray.
    // `#[cfg]` may keep both forms: then both are answers.
    bool inline_module = false;
    bool file_module = false;
    for (const auto row : rows) {
        if (facts.defs.kind[row] != DefKind::module) {
            continue;
        }
        if (!rust_out_of_line(record, row)) {
            inline_module = true;
            continue;
        }
        file_module = true;
        if (const auto path = paths_.path_of(in, row)) {
            trace_->stems.insert(ws_.strings.intern(paths::stem(*path))); // it may appear
        }
    }
    // Who sees a file is said by the `mod`s that name it: of `#[cfg(a)] pub mod name;` and
    // `#[cfg(not(a))] mod name;`, whoever sees either. A path that compiles is of the build that
    // shows it. A file with no `mod` for it is seen as what its crate alone has.
    const auto files = need || (inline_module && !file_module) ? std::vector<ModuleFile>{}
                                                               : paths_.module_rows(in, name);
    FlatMap<FileId, RustSees> shown_by;
    for (const auto& [file, row] : files) {
        const auto shown =
            seen(row == kNone ? Visibility::internal : facts.defs.visibility[row], asker);
        if (shown == RustSees::no) {
            continue;
        }
        const auto [known, first] = shown_by.try_emplace(file, shown);
        if (first) {
            out.refs.push_back({file, kNone});
        } else if (shown == RustSees::yes) {
            known->second = shown;
        }
        if (row != kNone) {
            note(built(in.file, row), out);
        }
    }
    // With no `mod name;` here the file is no module of this one: a crate may be meant.
    out.doubt =
        out.doubt || (!out.refs.empty() && !file_module) ||
        std::ranges::any_of(shown_by, [](const auto& by) { return by.second == RustSees::maybe; });
    const auto add = [&](const auto& wanted) {
        for (const auto row : rows) {
            ++ws_.candidates_examined;
            const auto kind = facts.defs.kind[row];
            const auto around = facts.defs.parent[row];
            if (is_member(facts, row) || !wanted(kind) || rust_associated(record, row) ||
                (!files.empty() && kind == DefKind::module && rust_out_of_line(record, row))) {
                continue;
            }
            const bool variant = around != kNone && facts.defs.kind[around] != DefKind::module;
            const auto shown = variant ? RustSees::yes : seen(facts.defs.visibility[row], asker);
            if (shown == RustSees::no) {
                continue;
            }
            out.refs.push_back({in.file, row});
            note(built(in.file, row), out);
            out.doubt = out.doubt || shown == RustSees::maybe;
        }
    };
    const bool macros = need && rust_macro_name(*need) && ws_.cargo.proc_macros(in.file);
    add([&](DefKind kind) {
        return need ? rust_accepts(*need, kind) || (macros && kind == DefKind::function)
                    : goes_on(kind);
    });
    if (need && out.refs.empty()) {
        add([&](DefKind kind) { return rust_value_as_type(*need, kind); });
    }
    return out;
}

bool RustPaths::Query::writes_items(const RustSpace& in) {
    return once(paths_.writers_, in, [&] {
        const auto& record = rec(in.file);
        trace_->names.insert(
            ws_.strings.intern(rust_uses_of(ws_.files.path(in.file)))); // its calls
        // A macro of the project that writes no name beside its call, as every one of its name
        // does.
        const auto inert = [&](Sid name) {
            trace_->names.insert(name);
            bool any = false;
            for (const auto& e : ws_.names.by_name(name)) {
                ++ws_.candidates_examined;
                if (e.kind == DefKind::macro) {
                    const auto how = rec(e.ref.file).surface().defs.modifiers[e.ref.def];
                    any = (how & extract::modifier::inert) != 0;
                    if (!any) {
                        return false;
                    }
                }
            }
            return any || extract::rust_known_macro(ws_.strings.str(name));
        };
        const auto& calls = paths_.item_calls(in);
        for (const auto call : calls.written) {
            ++ws_.candidates_examined;
            const auto& macro = record.rust_item_calls[call].macro;
            if (!macro || !inert(*macro)) {
                return true;
            }
        }
        return std::ranges::any_of(calls.given, [&](std::uint32_t call) {
            ++ws_.candidates_examined;
            return hands(in.file, call) == RustHands::unknown;
        });
    });
}

bool RustPaths::Query::unseen_items(const RustSpace& in) {
    return once(paths_.unseen_, in, [&] {
        if (writes_items(in)) {
            return true;
        }
        const auto& uses = paths_.uses(in.file);
        const auto globs = uses.item_globs.find(in.inner);
        return globs != uses.item_globs.end() &&
               std::ranges::any_of(globs->second, [&](std::uint32_t row) {
                   ++ws_.candidates_examined;
                   return used(in, uses.all[row], std::nullopt).external;
               });
    });
}

RustFound RustPaths::Query::one_of(const RustSpace& in, std::string_view name, RustNeed need,
                                   const RustSpace& from, bool by_glob, bool again) {
    auto out = item(in, name, need, from, by_glob);
    out.open = out.open || ((out.refs.empty() || again) && unseen_items(in));
    return out;
}

RustFound RustPaths::Query::in_each(std::span<const SymRef> modules, bool others,
                                    std::string_view name, RustNeed need, const RustSpace& from,
                                    bool by_glob) {
    if (modules.size() == 1 && !others) {
        return item(space_of(modules.front()), name, need, from, by_glob);
    }
    // `mod a { .. }` under two `#[cfg]`s is one space: what either has is found in both.
    std::map<RustSpace, std::size_t> times;
    for (const auto module : modules) {
        ++times[space_of(module)];
    }
    RustFound out;
    for (const auto& [in, written] : times) {
        out.add(one_of(in, name, need, from, by_glob, written > 1));
    }
    return out;
}

RustFound RustPaths::Query::through(FileId file, const RustUse& use, std::string_view name,
                                    RustNeed need) {
    const RustSpace here{file, use.space};
    return shown(used(here, use, std::nullopt), here, name, need);
}

RustFound RustPaths::Query::shown(RustFound modules, const RustSpace& from, std::string_view name,
                                  RustNeed need) {
    // Where a build leaves its module out, the `use` is an error: it stands in none of those. A
    // crate of the name may be what it is of there.
    modules.absent = modules.absent && modules.external;
    auto out = in_each(modules.refs, modules.refs.size() > 1, name, need, from, true);
    out.external = out.external || modules.external;
    out.follow(modules);
    return out;
}

RustSees RustPaths::Query::sees(const RustSpace& from, const RustSpace& in,
                                std::string_view restriction) {
    depend_on_place(from.file);
    depend_on_place(in.file);
    return paths_.layout_.sees(from, in, restriction);
}

RustFound RustPaths::Query::imported(const RustSpace& in, std::string_view name, RustNeed need,
                                     const RustSpace& from, RustSees inside, bool through_globs) {
    trace_->names.insert(ws_.strings.intern(rust_uses_of(ws_.files.path(in.file))));
    const auto& uses = paths_.uses(in.file);
    const auto module = ref_of(in);
    if (!in.inner.empty() && module.def == kNone) {
        return {}; // an enum: no `use` in it
    }
    // The last byte of a module is in none of those inside it.
    const auto at = module.def == kNone
                        ? ScopedRows<Sid>::kOpen
                        : rec(in.file).surface().defs.range[module.def].bytes.end - 1;
    // A restricted re-export is seen in the module it names and those inside it;
    // where that is not known, it may be: an answer in doubt.
    const auto shown = [&](const RustUse& use) {
        ++ws_.candidates_examined;
        if (use.in_block || use.space != in.inner) {
            return RustSees::no;
        }
        if (use.reexport || inside == RustSees::yes) {
            return RustSees::yes;
        }
        return use.restriction.empty() ? inside : sees(from, in, use.restriction);
    };
    RustFound out;
    bool missed = false;
    // An answer of a `use` an `#[cfg]` may leave out, a crate not indexed too: what it hides may
    // be meant.
    bool conditional = false;
    bool left_out = false; // an answer is of a `use` that some build has not
    if (const auto sid = ws_.strings.find(name)) {
        uses.named.around(*sid, at, [&](const auto& entry) {
            const auto& use = uses.all[entry.row];
            if (const auto seen = shown(use); seen != RustSees::no) {
                const auto one = used(in, use, need);
                missed = missed || one.refs.empty();
                const auto stands = built(in.file, use);
                conditional = conditional || seen == RustSees::maybe || stands != RustHands::on;
                left_out = left_out || (stands != RustHands::on && !one.refs.empty());
                note(stands, out);
                out.doubt = out.doubt || seen == RustSees::maybe;
                out.add(one);
            }
            return true;
        });
    }
    const bool named = !out.refs.empty() || out.external;
    out.doubt = out.doubt || (missed && !out.refs.empty()); // another `use` is meant elsewhere
    if (!through_globs || (named && !conditional)) {
        return out;
    }
    std::vector<std::pair<const RustUse*, bool>> globs; // and whether it may be unseen
    uses.globs.around(0, at, [&](const auto& entry) {
        const auto& use = uses.all[entry.row];
        if (const auto seen = shown(use); seen != RustSees::no) {
            globs.emplace_back(&use, seen == RustSees::maybe);
        }
        return true;
    });
    for (const auto& [use, unseen] : globs) {
        auto one = through(in.file, *use, name, need);
        // A crate's glob says nothing about this name, but that it may have it.
        out.open = out.open || one.external;
        one.external = false;
        if (!one.refs.empty()) {
            const auto stands = built(in.file, *use);
            note(stands, one);
            left_out = left_out || stands != RustHands::on;
            one.doubt = one.doubt || unseen;
        }
        out.add(one);
    }
    // `#[cfg(windows)] use dep::f;` beside a glob that has an `f`: either.
    out.doubt = out.doubt || (out.external && !out.refs.empty());
    // A `use` that is always there leaves a macro no room for the name, whatever it leads to.
    out.open = out.open || (left_out && writes_items(in));
    return out;
}

bool RustPaths::Query::bound_as_other(const RustSpace& in, std::string_view name, RustNeed need,
                                      const RustSpace& from, const Asker& asker) {
    constexpr std::array<RustNeed, 3> kinds{std::nullopt, RefContext::read, RefContext::macro};
    return std::ranges::any_of(kinds, [&](RustNeed other) {
        return other != need && !imported(in, name, other, from, asker.inside, false).refs.empty();
    });
}

RustFound RustPaths::Query::look(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, const Asker& asker, Open& open) {
    const bool macro = need && rust_macro_name(*need);
    auto out = declared(in, name, need, asker);
    if (need == RefContext::macro && in.inner.empty() && paths_.layout_.is_root(in.file)) {
        exported(in.file, name, out); // `#[macro_export]`: at the crate's root
    }
    out.doubt = out.doubt || (macro && out.absent); // one above it in the text may be meant
    if (out.refs.empty()) {
        return imported(in, name, need, from, asker.inside, true);
    }
    if (!out.doubt) {
        open.declared = out;
    }
    // A name both declared and imported by a `use` compiles only when an `#[cfg]`
    // keeps one of them out: which one is the build's to say. A glob is shadowed,
    // unless the declaration is under an `#[cfg]` that may leave it out.
    const bool hides = !out.absent && !out.doubt;
    const auto also = imported(in, name, need, from, asker.inside, !hides);
    const bool outside = also.external && !bound_as_other(in, name, need, from, asker);
    if (outside || std::ranges::any_of(also.refs, [&](SymRef ref) {
            return std::ranges::find(out.refs, ref) == out.refs.end();
        })) {
        out.add(also);
        out.doubt = true;
    }
    // Where the build leaves the only one out, nothing has the name, unless what is not
    // seen here does.
    out.open = out.open || (out.absent && (also.open || writes_items(in)));
    return out;
}

} // namespace ulsp::analysis::resolve
