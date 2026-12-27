// The items a macro is given (FileFacts::given): whether they are where they are written, as
// the rules of the macro say. One of the workspace is read (extract/rust_macro_items.hpp),
// thread_local!, lazy_static! and pin_project! are known by name. What any other does with its
// tokens nobody here knows: its items are found, and nothing about them is certain.
#include "analysis/extract/rust_macro_names.hpp"
#include "lookup.hpp"
#include "records.hpp"
#include "rust_query.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;

namespace {

/// The segments of a macro's path as written; empty where it is more than names.
std::vector<std::string> segments(std::string_view path) {
    std::vector<std::string> out;
    if (path.find_first_of(" \t\r\n/<$") != std::string_view::npos) {
        return out;
    }
    for (auto rest = path;;) {
        const auto cut = rest.find("::");
        out.emplace_back(rest.substr(0, cut));
        if (cut == std::string_view::npos) {
            return out;
        }
        rest.remove_prefix(cut + 2);
    }
}

RustHands said_by(std::string_view told) {
    return told == extract::kRustHandsOn        ? RustHands::on
           : told == extract::kRustHandsOnBuilt ? RustHands::conditional
                                                : RustHands::unknown;
}

} // namespace

RustHands RustPaths::Query::asked(FileId file, std::uint32_t call) {
    const auto& facts = rec(file).surface();
    const auto at = facts.given->text[call].begin;
    const auto path = segments(facts.str(facts.given->macro[call]));
    if (path.empty()) {
        return RustHands::unknown;
    }
    // At the bracket: the first item may begin right behind it, `m!{mod a {}}`.
    auto module = extract::definition_at(facts, at - 1);
    while (module != kNone && facts.defs.kind[module] != DefKind::module) {
        module = facts.defs.parent[module];
    }
    const auto here = space_of({file, module});
    const auto& name = path.back();
    RustFound found;
    // The crate a name nobody here defines is from, where the file says it.
    const bool of_crate = path.size() == 2 || (path.size() == 3 && path.front().empty());
    std::string crate = path.size() == 1 ? "" : of_crate ? path[path.size() - 2] : "?";
    if (path.size() == 1) {
        found = textual(file, name, at);
        if (found.refs.empty()) {
            found = item(here, name, RefContext::macro, here);
        }
        const auto& uses = paths_.uses(file);
        uses.named.around(ws_.strings.intern(name), at, [&](const auto& entry) {
            const auto& use = uses.all[entry.row];
            ++ws_.candidates_examined;
            if (use.space == here.inner) {
                const bool plain =
                    use.path.size() == (use.of_crate ? 1U : 2U) && use.path.back() == name;
                const std::string from = plain ? use.path.front() : "?";
                crate = crate.empty() || crate == from ? from : "?"; // two, by an `#[cfg]`
            }
            return true;
        });
    } else {
        found = this->path(here, path, RefContext::macro, {});
    }
    if (found.refs.empty()) {
        return extract::rust_hands_on_macro(crate, name) ? RustHands::on : RustHands::unknown;
    }
    const auto ref = found.refs.front();
    return found.doubt || found.external || found.refs.size() != 1 || ref.def == kNone
               ? RustHands::unknown
               : said_by(rec(ref.file).surface().called_with(ref.def));
}

RustHands RustPaths::Query::hands_alone(FileId file, std::uint32_t call) {
    const std::pair key{file, call};
    if (const auto known = paths_.hands_.find(key); known != paths_.hands_.end()) {
        trace_->add(known->second.second);
        return known->second.first;
    }
    // A macro may be an item of the call that asks for it, by way of a `use`; and of another
    // call, whose macro is one of a third.
    constexpr int max_depth = 128;
    const auto [open, first] = calls_.insert(key);
    if (!first || depth_ == max_depth) {
        if (first) {
            calls_.erase(open);
        }
        cut_ = true;
        return RustHands::unknown;
    }
    RustTrace trace;
    auto* const around = std::exchange(trace_, &trace);
    const bool cut = std::exchange(cut_, false);
    ++depth_;
    const auto hands = asked(file, call);
    --depth_;
    trace_ = around;
    trace_->add(trace);
    calls_.erase(open);
    if (!cut_) {
        paths_.hands_.emplace(key, std::pair{hands, std::move(trace)});
    }
    cut_ = cut_ || cut;
    return hands;
}

RustHands RustPaths::Query::hands(FileId file, std::uint32_t call) {
    auto out = RustHands::on;
    for (; call != kNone && out != RustHands::unknown;
         call = rec(file).surface().given->outer[call]) {
        out = std::min(out, hands_alone(file, call));
    }
    return out;
}

RustHands RustPaths::Query::built(FileId file, std::uint32_t row) {
    namespace m = extract::modifier;
    const auto& facts = rec(file).surface();
    const auto modifiers = facts.defs.modifiers[row];
    const auto own = (modifiers & m::conditional) != 0 ? RustHands::conditional : RustHands::on;
    return (modifiers & m::given) == 0
               ? own
               : std::min(own, hands(file, facts.given->around(facts.defs.range[row].bytes.begin)));
}

RustHands RustPaths::Query::built(FileId file, const RustUse& use) {
    if (!use.given) {
        return use.conditional ? RustHands::conditional : RustHands::on;
    }
    const auto& facts = rec(file).surface();
    return hands(file, facts.given->around(facts.imports.range[use.row].bytes.begin));
}

bool Lookup::rust_handed_on(const Outcome& o) {
    const auto unknown = [&](FileId file, const extract::FileFacts& facts, std::uint32_t at) {
        const auto call = facts.given->around(at);
        if (call == kNone) {
            return false;
        }
        const auto [known, first] = rust_hands_.try_emplace({file, call}, RustHands::unknown);
        if (first) {
            RustTrace trace;
            known->second = ws_.rust.hands(file, call, trace);
            rust_depend(std::move(trace));
        }
        return known->second == RustHands::unknown;
    };
    // In one whose macro is not known the name may be spelled where another is meant by it: the
    // one it has is not certain, and several are not all there are.
    return (!o.certain() && !o.closed) ||
           (!unknown(file_, facts_, at_) && std::ranges::none_of(o.targets, [&](SymRef target) {
               const auto& facts = rec(target.file).surface();
               return target.def != kNone &&
                      unknown(target.file, facts, facts.defs.name_range[target.def].bytes.begin);
           }));
}

} // namespace ulsp::analysis::resolve
