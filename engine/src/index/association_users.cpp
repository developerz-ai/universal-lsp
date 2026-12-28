#include "index/association_users.hpp"

#include "analysis/extract/type_hints.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <cctype>
#include <set>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::kSeveral;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

/// `HtmlPart`, as an association spells the class, is `HTMLPart`.
bool same_class(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

/// Whether call `ref` is a `super`: of `def lines`, the `lines` behind that.
bool runs_overridden(const FileFacts& facts, std::uint32_t ref) {
    return facts.refs.context[ref] == RefContext::call &&
           facts.str(facts.refs.receiver[ref]) == "super";
}

/// What the method that call `ref` is written in calls on its own object there: `lines` of
/// `lines`, `self.lines` and `delegate :sum, to: :lines`, and not in a block that runs on another.
/// "" for a call on something else.
std::string_view called_on_itself(const FileFacts& facts, std::uint32_t ref) {
    const auto& refs = facts.refs;
    const auto receiver = facts.str(refs.receiver[ref]);
    if (refs.context[ref] == RefContext::call && hands_on(facts, ref)) {
        return receiver;
    }
    if (refs.context[ref] != RefContext::call || (!receiver.empty() && receiver != "self")) {
        return {};
    }
    auto blocks = facts.str(refs.receiver_type[ref]); // what they are given to
    while (!blocks.empty()) {
        const auto method = blocks.substr(0, blocks.find(' '));
        if (analysis::extract::ruby_evaluates(method)) {
            return {};
        }
        blocks.remove_prefix(std::min(blocks.size(), method.size() + 1));
    }
    return facts.str(refs.name[ref]);
}

} // namespace

const FileFacts& AssociationUsers::facts(std::uint32_t file) {
    auto& known = read_[file];
    if (!known) {
        known = snap_.files()[file]->extracted->full();
    }
    return *known;
}

std::optional<std::vector<std::uint32_t>> AssociationUsers::callers(Row holder, Row held) {
    const auto file = snap_.row_file(holder);
    const auto def = snap_.row_def(holder);
    const auto name = snap_.symbols().name(held);
    const FileFacts& in = facts(file);
    const auto& defs = in.defs;
    const auto& refs = in.refs;
    std::set<std::string_view> by; // what the model calls the associations
    bool other =
        false; // an `Admin::User`, which may be beside a `User`: `held` is not told from it
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == RefContext::association && refs.enclosing[r] == def &&
            same_class(in.str(refs.name[r]), name)) {
            auto called = in.str(refs.receiver_type[r]);
            called.remove_suffix(called.ends_with(kSeveral) ? kSeveral.size() : 0);
            by.insert(called);
            other = other || !in.str(refs.receiver[r]).empty();
        }
    }
    if (by.empty()) {
        return std::nullopt;
    }
    std::vector<std::uint32_t> out;
    if (other) {
        return out;
    }
    const auto method_of_it = [&](std::uint32_t d) {
        return d != kNone && defs.parent[d] == def && defs.kind[d] == DefKind::method &&
               (defs.modifiers[d] & analysis::extract::modifier::static_) == 0;
    };
    std::set<std::string_view> own; // `def lines`, which is called then
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (method_of_it(d)) {
            own.insert(in.str(defs.name[d]));
        }
    }
    std::set<std::uint32_t> found; // their methods
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto around = refs.enclosing[r];
        const bool overridden = runs_overridden(in, r);
        const auto call = overridden ? in.str(refs.name[r]) : called_on_itself(in, r);
        if (!call.empty() && method_of_it(around) && by.contains(call) &&
            (overridden || !own.contains(call)) && found.insert(around).second) {
            out.push_back(snap_.row_node(snap_.rows_of_file(file)[around]));
        }
    }
    return out;
}

std::vector<QueryEdge> AssociationUsers::follow(std::uint32_t node, std::vector<QueryEdge>& uses) {
    const auto& t = snap_.symbols();
    const auto& g = snap_.graph();
    const Row held = g.ref(node).row;
    std::vector<QueryEdge> holders;
    if (held == kNoIndex || !analysis::graph::names_type(t.kind[held])) {
        return holders;
    }
    std::vector<QueryEdge> through;
    std::erase_if(uses, [&](const QueryEdge& e) {
        const Row holder = g.ref(e.node).row;
        if (e.kind != EdgeKind::type_of || !certain(e) || holder == kNoIndex ||
            !analysis::graph::names_type(t.kind[holder])) {
            return false;
        }
        const auto* language = snap_.languages().find_by_name(t.language(holder));
        if (language == nullptr || language->spec().associations.models.empty()) {
            return false;
        }
        const auto by = callers(holder, held);
        if (!by) {
            return false;
        }
        for (const auto method : *by) {
            QueryEdge use = e;
            use.node = method;
            through.push_back(use);
        }
        holders.push_back(e);
        return true;
    });
    uses.insert(uses.end(), through.begin(), through.end());
    return holders;
}

} // namespace ulsp::indexer
