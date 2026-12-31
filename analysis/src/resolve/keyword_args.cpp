#include "keyword_args.hpp"

#include "python_uses.hpp"

#include <string_view>

namespace ulsp::analysis::resolve {
// Lookup is a friend of keyword_argument: the keyword-argument chain needs
// the same private resolution state as the bare-name chain without duplicating
// it here.
std::optional<KeywordTarget> keyword_argument(Lookup& lookup, std::uint32_t ref) {
    const auto& refs = lookup.facts_.refs;
    const auto* call = refs.keyword_owner(ref);
    if (call == nullptr || *call == extract::kNone) {
        return std::nullopt;
    }
    // Eligibility can change without editing the callable's name.
    const auto text = lookup.facts_.str(refs.name[ref]);
    lookup.consult(text);
    const auto callee = lookup.resolve(*call);
    if (!callee.certain() || callee.provenance != graph::Provenance::resolved) {
        return std::nullopt;
    }
    auto target = callee.targets.front();
    if (target.file >= lookup.ws_.records.size() || target.def == extract::kNone) {
        return std::nullopt;
    }
    if (const auto& called = lookup.ws_.records[target.file];
        called.language == "python" &&
        extract::names_type(called.surface().defs.kind[target.def])) {
        const auto made = PythonUses(lookup).constructor(target, text);
        if (!made) {
            return std::nullopt;
        }
        target = *made;
    }
    const auto& there = lookup.ws_.records[target.file].surface();
    const auto parameter = there.parameter(target.def, text);
    if (parameter == extract::kNone ||
        (there.params.keyword[parameter] & extract::Params::kByLabel) == 0) {
        return std::nullopt;
    }
    return KeywordTarget{ref, target, parameter};
}

void forget_labels(Workspace& ws, FileId file) {
    auto& targets = ws.records[file].keyword_targets;
    for (const auto& target : targets) {
        const auto readers = ws.labelled.find(target.callee.file);
        if (readers == ws.labelled.end()) {
            continue; // that file is gone, or names itself alone
        }
        readers->second.erase(file);
        if (readers->second.empty()) {
            ws.labelled.erase(readers);
        }
    }
    targets.clear();
}

bool Lookup::parameter_bound(std::string_view text, extract::RefContext context,
                             std::uint32_t enclosing) const {
    if (context != extract::RefContext::read && context != extract::RefContext::write &&
        context != extract::RefContext::call) {
        return false;
    }
    const bool python = self_.language == "python";
    for (auto e = enclosing; e != extract::kNone; e = facts_.defs.parent[e]) {
        // Python's `def cut(size=size)`: a default is read before there is a parameter.
        const bool ahead = python && at_ < facts_.defs.signature[e].end;
        if (!ahead && facts_.parameter(e, text) != extract::kNone) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve
