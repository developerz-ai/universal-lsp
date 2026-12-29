// Decorated definitions in a class body: what a decorator leaves of the function's type.
#include "generator.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::types::detail {
namespace {

/// What the decorators of a Python method leave of its declared result.
enum class Decorated : std::uint8_t {
    unknown,
    method,
    class_method,
    static_method,
    property,
    accessor // `@size.setter`: the property is the getter's
};

Decorated decorated_as(const std::vector<std::string_view>& decorators) {
    auto out = Decorated::method;
    for (const auto d : decorators) {
        // `@abc.abstractmethod`, `@typing.override`: markers, the function as it is.
        const auto last = d.substr(d.rfind('.') + 1); // npos + 1 is 0
        if (last == "abstractmethod" || last == "override" || last == "final") {
            continue;
        }
        const bool accessor = last.size() < d.size() && (last == "setter" || last == "deleter");
        const auto as = accessor                                       ? Decorated::accessor
                        : d == "classmethod"                           ? Decorated::class_method
                        : d == "staticmethod"                          ? Decorated::static_method
                        : d == "property" || last == "cached_property" ? Decorated::property
                                                                       : Decorated::unknown;
        if (as == Decorated::unknown || out != Decorated::method) {
            return Decorated::unknown; // what it gives is anyone's guess
        }
        out = as;
    }
    return out;
}

} // namespace

bool Generator::wrapped_member(TSNode m, Sym klass, TermId self, int depth) {
    std::vector<std::pair<TSNode, const NodeRule*>> inner;
    for (const auto c : named(m)) {
        const auto* r = rule(c);
        if (r != nullptr && (r->role == Role::function || r->role == Role::field)) {
            inner.emplace_back(c, r);
        }
    }
    if (inner.empty()) {
        return false;
    }
    std::vector<std::string_view> decorators;
    for (const auto c : named(m)) {
        if (std::ranges::none_of(inner, [c](const auto& i) { return ts_node_eq(i.first, c); })) {
            (void)expr(c, depth + 1);
            decorators.push_back(text(named(c).empty() ? c : named(c).front()));
        }
    }
    const auto as = rules_.style == Style::python ? decorated_as(decorators) : Decorated::unknown;
    for (const auto& [c, r] : inner) {
        const auto name = field(c, r->name);
        if (ts_node_is_null(name)) {
            continue;
        }
        // A decorator may make it anything: its slot is unknown but for Python's own. In it `self`
        // is the object all the same, and `cls` the class, or one below it.
        const auto member = store_.intern(text(name));
        const auto& slots = solver_.klass(klass).members;
        const bool getter_seen = slots.find(member) != slots.end();
        auto gives = store_.unknown();
        self_.push_back(self);
        if (r->role == Role::function) {
            if (r->method && as != Decorated::static_method) {
                const auto parameters = named(field(c, r->parameters));
                receiver_first_ =
                    as == Decorated::class_method ? store_.statics(solver_.self_type(klass))
                    : !parameters.empty() && text(parameters.front()) == "self" ? self
                                                                                : store_.unknown();
            }
            TermId result = kNoId;
            const auto f = function(c, *r, kNoId, depth, &result);
            if (as == Decorated::property) {
                gives = result;
                site(name, SiteKind::def_type, result);
            } else if (as != Decorated::unknown && as != Decorated::accessor) {
                const auto all = store_.args(f);
                const bool bound = as != Decorated::static_method && all.size() > 1;
                const std::vector<TermId> rest(all.begin() + (bound ? 1 : 0), all.end() - 1);
                gives = store_.function(rest, all.back(), store_.term(f).name);
                site(name, SiteKind::def_type, result);
            } else if (provided_.provider(name)) {
                site(name, SiteKind::def_type, result);
            }
            if (as == Decorated::class_method || as == Decorated::static_method) {
                equal(slot(solver_, klass, member, true), gives, name, "class.decorated");
            }
            checks_.methods.insert_or_assign(method_key(klass, false, member),
                                             Arity{.min = 0, .max = 0, .known = false});
        }
        self_.pop_back();
        if (as != Decorated::accessor || !getter_seen) {
            equal(slot(solver_, klass, member, false), gives, name, "class.decorated");
        }
    }
    return true;
}

} // namespace ulsp::analysis::types::detail
