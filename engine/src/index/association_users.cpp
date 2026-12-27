#include "index/association_users.hpp"

#include "analysis/extract/association_class.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

/// `HtmlPart`, as an association spells the class, is `HTMLPart`.
bool same_class(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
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
    std::vector<std::uint32_t> by; // the associations
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == RefContext::association && refs.enclosing[r] == def &&
            same_class(in.str(refs.name[r]), name)) {
            by.push_back(r);
        }
    }
    if (by.empty()) {
        return std::nullopt;
    }
    std::vector<std::uint32_t> out;
    if (std::ranges::any_of(by, [&](auto r) { return !in.str(refs.receiver[r]).empty(); })) {
        return out; // `Admin::User` beside a `User`: which of them has which name is not told
    }
    const auto* language = snap_.languages().find_by_name(in.language);
    const auto& singular = language->spec().associations.singular;
    // `:line_items` is as long as the call of it and its colon. A `class_name: "LineItem"` says
    // nothing of what the association is called.
    const auto names_it = [&](std::string_view call) {
        return std::ranges::any_of(by, [&](std::uint32_t r) {
            const auto& written = refs.range[r].bytes;
            return written.end - written.begin == call.size() + 1 &&
                   (same_class(analysis::extract::association_class(call, nullptr), name) ||
                    same_class(analysis::extract::association_class(call, &singular), name));
        });
    };
    const auto method_of_it = [&](std::uint32_t d) {
        return d != kNone && defs.parent[d] == def && defs.kind[d] == DefKind::method &&
               (defs.modifiers[d] & analysis::extract::modifier::static_) == 0;
    };
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto around = refs.enclosing[r];
        const auto call = called_on_itself(in, r);
        if (call.empty() || !method_of_it(around) || !names_it(call)) {
            continue;
        }
        bool its_own = false; // `def lines`, which is called then
        for (std::uint32_t d = 0; d < defs.size() && !its_own; ++d) {
            its_own = method_of_it(d) && in.str(defs.name[d]) == call;
        }
        const auto node = snap_.row_node(snap_.rows_of_file(file)[around]);
        if (!its_own && std::ranges::find(out, node) == out.end()) {
            out.push_back(node);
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
