#include "swift_labels.hpp"

#include "analysis/extract/type_hints.hpp"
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
    bool by_default = false;

    /// A parameter of one argument, which has to be given where it has no default.
    bool alone() const { return !first && !many; }

    /// Whether a call may leave it out.
    bool spare() const { return !alone() || by_default; }
};

/// As many parameters, and arguments of a call, nobody writes: past it nothing is compared.
constexpr std::size_t kMostSteps = 1U << 16U;

struct Takes {
    std::vector<Labelled> arguments;

    /// Behind the parameter that starts at `i`, when no argument is given to it.
    std::size_t past(std::size_t i) const { return i + (arguments[i].first ? 2 : 1); }

    /// Of its parameters of one argument, those without a default. `least` (Arity) has them, and
    /// where some take any number all of these but one.
    std::size_t needed(std::size_t least) const {
        const auto open = static_cast<std::size_t>(
            std::ranges::count_if(arguments, [](const Labelled& each) { return each.first; }));
        const auto more = open == 0 ? 0 : open - 1;
        return least - std::min(least, more);
    }

    /// And how many a call may leave out.
    std::size_t defaults(std::size_t least) const {
        const auto all =
            static_cast<std::size_t>(std::ranges::count_if(arguments, &Labelled::alone));
        return all - std::min(all, needed(least));
    }
};

/// `parameters` as Defs::parameters has them, `defaults` what stands behind kAccepts there.
Takes labelled(std::string_view parameters, std::string_view defaults = {}) {
    Takes out;
    for (auto list = parameters.substr(1, parameters.size() - 2); !list.empty();) {
        const auto one = take_type(list);
        const bool block = one.find("->") != std::string_view::npos;
        const bool several = one.ends_with("...");
        auto type = one.substr(std::min(one.find(':') + 1, one.size()));
        type.remove_suffix(type.size() - std::min(type.find_last_not_of("?!.") + 1, type.size()));
        const bool value = !block && (built_in(type) || array_type(type));
        out.arguments.push_back({.label = bare(one.substr(0, one.find(':'))),
                                 .block = block,
                                 .value = value,
                                 .first = several,
                                 .by_default = defaults.starts_with(extract::kByDefault)});
        defaults.remove_prefix(std::min<std::size_t>(defaults.size(), 1));
        if (several) {
            out.arguments.push_back({.label = "_", .block = block, .value = value, .many = true});
        }
    }
    return out;
}

/// Whether `Till.open(till)` gives the method `def` of that till, and no argument to it.
bool of_an_instance(const FileRecord& there, std::uint32_t def) {
    const auto& defs = there.surface().defs;
    return defs.kind[def] == extract::DefKind::method && !there.is_static(def) &&
           there.surface().str(defs.name[def]) != "init";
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
    if (labels.starts_with('?')) {
        if (of_an_instance(there, def)) {
            return true;
        }
        labels.remove_prefix(1);
    }
    const auto said = there.surface().called_with(def);
    const auto takes =
        labelled(parameters, said.substr(std::min(parameters.size() + 1, said.size())));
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
    const auto given = call.labels.size() + call.blocks.size();
    if ((all.size() + 1) * (given + 1) > kMostSteps) {
        return true;
    }
    const auto takes_it = [&](const Labelled& each, std::size_t next) {
        if (next < call.labels.size()) {
            return each.label == call.labels[next];
        }
        const auto label = call.blocks[next - call.labels.size()];
        return !each.value && (label == "_" || each.label == label); // the first one has none
    };
    // Whether the parameters from `at` on take what is given from `next` on, and need no more. The
    // first that may take a block is not always the one: a later one may need it.
    std::vector<bool> table((all.size() + 1) * (given + 1));
    const auto place = [&](std::size_t at, std::size_t next) { return (at * (given + 1)) + next; };
    for (auto at = all.size() + 1; at-- > 0;) {
        for (auto next = given + 1; next-- > 0;) {
            bool fits = at == all.size() && next == given;
            if (at < all.size() && all[at].spare()) {
                fits = table[place(takes.past(at), next)];
            }
            if (at < all.size() && next < given && takes_it(all[at], next)) {
                fits = fits || table[place(all[at].many ? at : at + 1, next + 1)];
            }
            table[place(at, next)] = fits;
        }
    }
    return table[0];
}

bool one_call_fits(const FileRecord& a, std::uint32_t own, const FileRecord& b,
                   std::uint32_t other) {
    const auto mine = a.surface().parameters_of(own);
    const auto its = b.surface().parameters_of(other);
    if (mine.empty() || its.empty()) {
        return true; // not told
    }
    const auto counts = counts_of(a, own);
    const auto other_counts = counts_of(b, other);
    if (!counts || !other_counts) {
        return true;
    }
    const auto left = labelled(mine);
    const auto right = labelled(its);
    const auto lefts = left.arguments.size();
    const auto rights = right.arguments.size();
    const auto lacks = left.defaults(counts->least);
    if ((lefts + 1) * (rights + 1) * (lacks + 1) > kMostSteps) {
        return true;
    }
    // Of the arguments from `i` and `j` on: how many of the right ones have to be left out at
    // least, where no more than `k` of the left ones are.
    const auto never = rights + 1;
    std::vector<std::size_t> table((lefts + 1) * (rights + 1) * (lacks + 1), never);
    const auto fewest = [&](std::size_t i, std::size_t j, std::size_t k) -> std::size_t& {
        return table[(((i * (rights + 1)) + j) * (lacks + 1)) + k];
    };
    for (auto i = lefts + 1; i-- > 0;) {
        for (auto j = rights + 1; j-- > 0;) {
            for (std::size_t k = 0; k <= lacks; ++k) {
                auto least = i == lefts && j == rights ? 0 : never;
                if (i < lefts) {
                    const std::size_t out = left.arguments[i].alone() ? 1 : 0;
                    least = k < out ? least : std::min(least, fewest(left.past(i), j, k - out));
                }
                if (j < rights) {
                    const std::size_t out = right.arguments[j].alone() ? 1 : 0;
                    least = std::min(least, out + fewest(i, right.past(j), k));
                }
                if (i < lefts && j < rights) {
                    const auto& l = left.arguments[i];
                    const auto& r = right.arguments[j];
                    if (l.label == r.label || (l.block && r.block)) {
                        least = std::min(least, fewest(l.many && !r.many ? i : i + 1,
                                                       r.many && !l.many ? j : j + 1, k));
                    }
                }
                fewest(i, j, k) = least;
            }
        }
    }
    return fewest(0, 0, lacks) <= right.defaults(other_counts->least);
}

} // namespace ulsp::analysis::resolve
