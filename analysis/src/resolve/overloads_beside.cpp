// Whether a method that a rule passed over may be meant beside the one it chose. No types of
// arguments are compared: an override is that method again, Swift's labels tell two apart that no
// call fits both, and a call on a class names nothing of an instance.
#include "overloads.hpp"
#include "override_types.hpp"
#include "overrides.hpp"
#include "quoted_programs.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;

/// An argument that a Swift method takes, `twice:Bool`. `values:Int...` is two: one of its label,
/// and any number behind that, which have none.
struct Labelled {
    std::string_view label;
    bool block = false; // which stands behind the call, and has no label there
    bool first = false; // of `Int...`: without it there are none behind it
    bool many = false;  // the ones behind it
};

struct Takes {
    std::vector<Labelled> arguments;
    std::size_t parameters = 0;

    /// Behind the parameter that starts at `i`, when no argument is given to it.
    std::size_t past(std::size_t i) const { return i + (arguments[i].first ? 2 : 1); }
};

Takes labelled(std::string_view parameters) {
    Takes out;
    for (auto list = parameters.substr(1, parameters.size() - 2); !list.empty();) {
        ++out.parameters;
        const auto one = take_type(list);
        const bool block = one.find("->") != std::string_view::npos;
        const bool several = one.ends_with("...");
        out.arguments.push_back(
            {.label = one.substr(0, one.find(':')), .block = block, .first = several});
        if (several) {
            out.arguments.push_back({.label = "_", .block = block, .many = true});
        }
    }
    return out;
}

/// Whether some call fits two Swift methods by its labels, and by how many arguments each needs:
/// `open("x")` is one of `open(_ n: Int)` and of `open(_ s: String, twice: Bool = false)`.
bool one_call_fits(const FileRecord& a, std::uint32_t own, const FileRecord& b,
                   std::uint32_t other) {
    const auto mine = a.surface().parameters_of(own);
    const auto its = b.surface().parameters_of(other);
    if (mine.empty() || its.empty()) {
        return true; // not told
    }
    const auto left = labelled(mine);
    const auto right = labelled(its);
    // The most arguments that both take, of those from these two on: a list has no more than 512
    // bytes (extract::detail::parameters_of).
    std::vector<std::vector<std::size_t>> most(
        left.arguments.size() + 1, std::vector<std::size_t>(right.arguments.size() + 1));
    for (auto i = left.arguments.size(); i-- > 0;) {
        for (auto j = right.arguments.size(); j-- > 0;) {
            const auto& l = left.arguments[i];
            const auto& r = right.arguments[j];
            most[i][j] = std::max(most[left.past(i)][j], most[i][right.past(j)]);
            if (l.label == r.label || (l.block && r.block)) {
                const auto& next = most[l.many && !r.many ? i : i + 1];
                most[i][j] = std::max(most[i][j], 1 + next[r.many && !l.many ? j : j + 1]);
            }
        }
    }
    const auto needs = [](const FileRecord& of, std::uint32_t def, std::size_t all) {
        const auto counts = counts_of(of, def);
        return counts ? std::size_t{counts->least} : all;
    };
    return most[0][0] >=
           std::max(needs(a, own, left.parameters), needs(b, other, right.parameters));
}

} // namespace

std::optional<bool> Overloads::of_class(std::uint32_t ref) const {
    const auto& facts = in_.facts_;
    const auto& refs = facts.refs;
    const auto& language = in_.self_.language;
    // Kotlin's of an object are of no class, `Big::of` may be either's, and C++ asks its scopes.
    if (language == "kotlin" || language == "cpp" || refs.context[ref] != RefContext::call) {
        return std::nullopt;
    }
    const auto receiver = facts.str(refs.receiver[ref]);
    const auto from = scope_of(facts, ref);
    if (language == "swift") { // where nothing here says of a `class func` that it is no instance's
        const bool value = refs.receiver_via[ref] == extract::TypeVia::type && receiver != "self";
        return value ? std::optional(false) : std::nullopt;
    }
    if (receiver.empty()) {
        auto around = from;
        while (around != kNone && !extract::is_member(facts, around)) {
            around = facts.defs.parent[around];
        }
        const bool in_static = around != kNone && in_.self_.is_static(around);
        return in_static ? std::optional(true) : std::nullopt;
    }
    if (refs.receiver_via[ref] != extract::TypeVia::none) { // a value; Java's names both
        const bool told = refs.receiver_via[ref] == extract::TypeVia::type && language != "java";
        return told ? std::optional(false) : std::nullopt;
    }
    const bool names_class =
        !in_.variable_named(receiver, from) && in_.types_named(receiver, from).certain();
    return names_class ? std::optional(true) : std::nullopt;
}

bool Overloads::overrides(SymRef own, SymRef member, const std::vector<SymRef>& beside) const {
    Lookup at(in_.ws_, own.file, in_.rec(own.file).surface(), in_.consulted_, in_.stems_);
    std::vector<ResolvedEdge> unused;
    Overrides rules(in_.ws_, own.file, at, unused);
    const auto same = rules.same(own, member);
    const auto& language = in_.rec(own.file).language;
    if (same != Tri::maybe || language == "cpp") {
        // `int` and `const char*` may be one type to C++, and a `using` is there for another.
        return same == Tri::yes;
    }
    const auto& mine = in_.rec(own.file).surface();
    const auto said = mine.parameters_of(own.def);
    if (!said.empty() && said == in_.rec(member.file).surface().parameters_of(member.def)) {
        return true; // a type that both spell so
    }
    // `Int` over `T`, or beside `[Int]`: where it does not say that it overrides one, it is
    // another, but for what an interface asks for. Kotlin alone wants the word there.
    const auto cls = class_of(member);
    if (!cls || (mine.defs.modifiers[own.def] & extract::modifier::override_) == 0) {
        return cls && language != "kotlin" &&
               in_.rec(cls->file).surface().defs.kind[cls->def] == DefKind::interface;
    }
    return std::ranges::none_of(beside, [&](SymRef other) { // it overrides that one, not this
        return other != member && other.def != kNone && rules.same(own, other) == Tri::yes;
    });
}

bool Overloads::stands_beside(SymRef member, const std::vector<SymRef>& found,
                              const std::vector<SymRef>& beside) const {
    if (member.def == kNone || std::ranges::find(found, member) != found.end()) {
        return false;
    }
    const auto& there = in_.rec(member.file);
    if (!extract::callable(there.surface().defs.kind[member.def]) || takes(member) == Tri::no) {
        return false;
    }
    const auto counts = in_.passed_ ? counts_of(there, member.def) : std::nullopt; // C++
    if (counts && (*in_.passed_ < counts->least ||
                   (*in_.passed_ > counts->most && counts->most != extract::kAnyArity))) {
        return false;
    }
    if (there.language == "swift" && (in_.swift_sees(member) == Lookup::Reach::no ||
                                      std::ranges::none_of(found, [&](SymRef own) {
                                          return one_call_fits(in_.rec(own.file), own.def, there,
                                                               member.def);
                                      }))) {
        return false;
    }
    return std::ranges::none_of(found, [&](SymRef own) { return overrides(own, member, beside); });
}

} // namespace ulsp::analysis::resolve
