// TypeScript's `type Both = Named & Timed & { at: Date }`: a type of its own, whose members are
// those written in it and those of the types it names, which are its bases.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

std::vector<TSNode> Generator::own_members_of(TSNode body, Sym sym, int depth) {
    const auto intersection = [](TSNode n) {
        return !ts_node_is_null(n) && std::string_view(ts_node_type(n)) == "intersection_type";
    };
    if (rules_.style != Style::typescript || !intersection(body)) {
        return named(body);
    }
    std::vector<TSNode> out;
    // In the order they are written: of two that have a member, the first is meant.
    std::vector<TSNode> pending{body};
    while (!pending.empty() && !cancelled()) {
        const auto part = pending.back();
        pending.pop_back();
        if (intersection(part)) { // two at a time: `(A & B) & C`
            const auto inner = named(part);
            pending.insert(pending.end(), inner.rbegin(), inner.rend());
            continue;
        }
        if (annotation_rule(part) == nullptr) {
            if (std::string_view(ts_node_type(part)) == "object_type") {
                const auto inner = named(part);
                out.insert(out.end(), inner.begin(), inner.end());
            } else {
                solver_.klass(sym).bases.push_back(kNoId); // what it adds is not known
                solver_.klass(sym).base_types.push_back(kNoId);
            }
            continue;
        }
        const auto type = annotation(part, depth + 1);
        const auto& t = store_.term(type);
        const bool known = t.kind == TermKind::nominal && t.name != sym;
        const auto base = known ? t.name : kNoId;
        auto& info = solver_.klass(sym);
        info.bases.push_back(base);
        info.base_types.push_back(known ? type : kNoId);
    }
    return out;
}

} // namespace ulsp::analysis::types::detail
