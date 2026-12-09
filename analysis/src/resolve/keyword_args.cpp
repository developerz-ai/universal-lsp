#include "keyword_args.hpp"

#include "imports.hpp"
#include "paths.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

/// Find the nearest call reference whose name capture starts before `at`.
std::optional<std::uint32_t> preceding_call(const extract::FileFacts& facts, std::uint32_t at) {
    const auto& refs = facts.refs;
    std::optional<std::uint32_t> call;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.context[i] != RefContext::call || refs.range[i].bytes.begin >= at) {
            continue;
        }
        if (!call || refs.range[i].bytes.begin >= refs.range[*call].bytes.begin) {
            call = i;
        }
    }
    return call;
}

/// Append the `text` parameter of `target` to `params`.
void matching_params(const Workspace& ws, SymRef target, std::string_view text,
                     std::vector<SymRef>& params) {
    if (target.file >= ws.records.size()) {
        return;
    }
    const auto& there = ws.records[target.file];
    const auto& defs = there.facts().defs;
    const auto sep = there.sep.front();
    for (std::uint32_t p = 0; p < defs.size(); ++p) {
        if (defs.parent[p] != target.def || defs.kind[p] != DefKind::variable) {
            continue;
        }
        const auto q = there.facts().str(defs.qualified_name[p]);
        if (q.size() > text.size() && q.ends_with(text) && q[q.size() - text.size() - 1] == sep) {
            params.push_back({target.file, p});
        }
    }
}

} // namespace

// Lookup is a friend of keyword_argument: the keyword-argument chain needs
// the same private resolution state as the bare-name chain without duplicating
// it here.
std::optional<Outcome> keyword_argument(Lookup& lookup, std::uint32_t ref, std::string_view text) {
    const auto& facts = lookup.self_.facts();
    const auto call =
        preceding_call(facts, static_cast<std::uint32_t>(facts.refs.range[ref].bytes.begin));
    if (!call) {
        return {};
    }
    const auto callee = facts.str(facts.refs.name[*call]);
    const auto sep = lookup.self_.sep.front();
    const auto dot = callee.rfind(sep);
    const auto name = dot == std::string_view::npos ? callee : callee.substr(dot + 1);

    // Resolve the call independent of the caller's scope: a nested function of
    // the same name must not shadow the called one.
    std::vector<SymRef> targets;
    if (const auto target = lookup.by_name(name, RefContext::read, extract::kNone);
        target.kind != Outcome::Kind::none) {
        targets = target.targets;
    } else {
        for (const auto d : lookup.self_.by_name.find(lookup.consult(name))) {
            targets.push_back({lookup.file_, d});
        }
    }
    std::vector<SymRef> params;
    for (const auto target : targets) {
        matching_params(lookup.ws_, target, text, params);
    }
    if (params.empty()) {
        if (auto o = lookup.imported(lookup.consult(name), name, RefContext::read);
            o.kind != Outcome::Kind::none && o.targets.size() == 1 &&
            o.targets.front().file != lookup.file_) {
            matching_params(lookup.ws_, o.targets.front(), text, params);
        }
    }
    if (params.empty()) {
        return {};
    }
    return Outcome::of(std::move(params), Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
