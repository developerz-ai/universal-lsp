#include "cli/args.hpp"

#include <algorithm>
#include <charconv>

namespace ulsp::cli {
namespace {

core::ConfigError usage_error(const std::string& problem, std::string_view verb) {
    return core::ConfigError("ulsp command line", problem,
                             verb.empty()
                                 ? std::string("run `ulsp --help` for usage")
                                 : "run `ulsp --help` for `" + std::string(verb) + "` usage");
}

} // namespace

std::optional<std::string> Parsed::value(std::string_view flag) const {
    const auto it = flags.find(flag);
    return it == flags.end() ? std::nullopt : std::optional<std::string>(it->second);
}

std::size_t Parsed::number(std::string_view flag, std::size_t fallback) const {
    const auto v = value(flag);
    if (!v) {
        return fallback;
    }
    std::size_t n = 0;
    const auto [end, ec] = std::from_chars(v->data(), v->data() + v->size(), n);
    if (ec != std::errc{} || end != v->data() + v->size() || n == 0) {
        throw UsageError(std::string(flag) + " takes a positive integer, got '" + *v + "'",
                         "run `ulsp --help` for usage");
    }
    return n;
}

core::Result<Parsed> parse_args(std::span<const std::string_view> args,
                                std::span<const VerbSpec> verbs) {
    if (args.empty()) {
        return core::fail(usage_error("no command given", ""));
    }
    const auto verb = std::find_if(verbs.begin(), verbs.end(),
                                   [&](const VerbSpec& v) { return v.name == args.front(); });
    if (verb == verbs.end()) {
        return core::fail(usage_error("unknown command '" + std::string(args.front()) + "'", ""));
    }
    Parsed parsed;
    parsed.verb = &*verb;
    bool flags_done = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (flags_done || !arg.starts_with("--") || arg == "-") {
            parsed.positional.emplace_back(arg);
            continue;
        }
        if (arg == "--") {
            flags_done = true;
            continue;
        }
        const auto eq = arg.find('=');
        const std::string_view name = arg.substr(0, eq);
        const auto spec = std::find_if(verb->flags.begin(), verb->flags.end(),
                                       [&](const FlagSpec& f) { return f.name == name; });
        if (spec == verb->flags.end()) {
            return core::fail(usage_error("`" + std::string(verb->name) + "` has no option '" +
                                              std::string(name) + "'",
                                          verb->name));
        }
        std::string value;
        if (spec->takes_value) {
            if (eq != std::string_view::npos) {
                value = std::string(arg.substr(eq + 1));
            } else if (i + 1 < args.size()) {
                value = std::string(args[++i]);
            } else {
                return core::fail(usage_error(std::string(name) + " needs a value", verb->name));
            }
        } else if (eq != std::string_view::npos) {
            return core::fail(usage_error(std::string(name) + " takes no value", verb->name));
        }
        parsed.flags.insert_or_assign(std::string(name), std::move(value));
    }
    if (parsed.positional.size() < verb->min_positional ||
        parsed.positional.size() > verb->max_positional) {
        return core::fail(usage_error("`" + std::string(verb->name) + " " +
                                          std::string(verb->operands) + "`: got " +
                                          std::to_string(parsed.positional.size()) + " operands",
                                      verb->name));
    }
    return parsed;
}

std::string usage_text(std::span<const VerbSpec> verbs) {
    std::string out = "usage: ulsp <command> [options]\n\n";
    for (const VerbSpec& v : verbs) {
        std::string head = "  ulsp " + std::string(v.name);
        if (!v.operands.empty()) {
            head += " " + std::string(v.operands);
        }
        out += head + "\n      " + std::string(v.summary) + "\n";
        for (const FlagSpec& f : v.flags) {
            out += "      " + std::string(f.name) + (f.takes_value ? " <value>" : "") + "  " +
                   std::string(f.help) + "\n";
        }
    }
    out += "\nexit codes: 0 ok, 1 verdict false, 2 usage, 3 index unusable, 4 internal error\n";
    return out;
}

} // namespace ulsp::cli
