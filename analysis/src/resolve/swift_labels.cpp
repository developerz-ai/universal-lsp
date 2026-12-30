#include "swift_labels.hpp"

#include "overloads.hpp"
#include "override_types.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// `` `in` `` and `in` are one label.
std::string_view bare(std::string_view label) {
    const bool quoted = label.size() > 2 && label.front() == '`' && label.back() == '`';
    return quoted ? label.substr(1, label.size() - 2) : label;
}

/// An argument that a Swift method takes, `twice:Bool`. `values:Int...` is two: one of its label,
/// and any number behind that, which have none.
struct Labelled {
    std::string_view label;
    bool block = false; // which stands behind the call, and has no label there
    bool value = false; // which cannot stand there: a list, a number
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
        auto type = one.substr(std::min(one.find(':') + 1, one.size()));
        type.remove_suffix(type.size() - std::min(type.find_last_not_of("?!.") + 1, type.size()));
        const bool value = !block && (built_in(type) || array_type(type));
        out.arguments.push_back({.label = bare(one.substr(0, one.find(':'))),
                                 .block = block,
                                 .value = value,
                                 .first = several});
        if (several) {
            out.arguments.push_back({.label = "_", .block = block, .value = value, .many = true});
        }
    }
    return out;
}

/// What a call writes: `labels` before the arguments between its parentheses, `blocks` before those
/// behind them. `exact`: it names the method, and leaves nothing out.
struct Written {
    std::vector<std::string_view> labels;
    std::vector<std::string_view> blocks;
    bool exact = false;
};

Written written(std::string_view text) {
    Written out{.labels = {}, .blocks = {}, .exact = text.starts_with('=')};
    text.remove_prefix(out.exact ? 2 : 1);
    const auto close = text.find(')');
    for (auto list = text.substr(0, close); !list.empty();) {
        const auto comma = std::min(list.find(','), list.size());
        out.labels.push_back(bare(list.substr(0, comma)));
        list.remove_prefix(std::min(comma + 1, list.size()));
    }
    for (auto rest = text.substr(close + 1); !rest.empty();) {
        const auto next = std::min(rest.find('{', 1), rest.size());
        out.blocks.push_back(bare(rest.substr(1, next - 1)));
        rest.remove_prefix(next);
    }
    return out;
}

} // namespace

std::string_view swift_labels_of(const extract::FileFacts& facts, std::uint32_t ref) {
    if (facts.language != "swift") {
        return {};
    }
    const auto& cpp = *facts.cpp;
    const auto at = std::ranges::lower_bound(cpp.argument_call, ref);
    return at == cpp.argument_call.end() || *at != ref
               ? std::string_view{}
               : facts.str(
                     cpp.argument_type[static_cast<std::size_t>(at - cpp.argument_call.begin())]);
}

bool labels_fit(const FileRecord& there, std::uint32_t def, std::string_view labels) {
    const auto parameters = there.surface().parameters_of(def);
    if (parameters.empty() || labels.empty() || parameters.find(":repeat ") != parameters.npos) {
        return true; // not told, no function, or of as many as its type parameters stand for
    }
    const auto takes = labelled(parameters);
    const auto call = written(labels);
    const auto& all = takes.arguments;
    if (call.exact) {
        std::vector<std::string_view> own;
        for (const auto& each : all) {
            if (!each.many) {
                own.push_back(each.label);
            }
        }
        return own == call.labels;
    }
    std::size_t at = 0;
    for (const auto label : call.labels) { // one that is left out has a default
        while (at < all.size() && all[at].label != label) {
            at = takes.past(at);
        }
        if (at >= all.size()) {
            return false;
        }
        at += all[at].many ? 0U : 1U;
    }
    at += at < all.size() && all[at].many ? 1U : 0U;
    for (const auto label : call.blocks) { // the first one has none
        while (at < all.size() && (label == "_" ? all[at].value : all[at].label != label)) {
            at = takes.past(at);
        }
        if (at >= all.size()) {
            return false;
        }
        ++at;
    }
    const auto counts = counts_of(there, def);
    return !counts || counts->least <= call.labels.size() + call.blocks.size();
}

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

} // namespace ulsp::analysis::resolve
