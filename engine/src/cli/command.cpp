// The command table, and parsing one command line against it.
#include "engine/cli/command.hpp"

#include "cli/command_rows.hpp"
#include "engine/core/nearest.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/core/units.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <system_error>

namespace ulsp::cli {
namespace {

constexpr std::array<ExitCode, 5> codes{{
    {Exit::ok, "ok", "it did it, or the answer is yes"},
    {Exit::verdict_false, "false",
     "it ran, and the answer is no: `ulsp <command> --help` says to what"},
    {Exit::usage, "usage",
     "the command line, a file it names, a client's config or an environment variable is wrong"},
    {Exit::unusable, "unusable",
     "the repository is not ready: no index, a broken one, one behind the files on disk, or a "
     "wrong `ulsp.toml` or `ulsp.lock`"},
    {Exit::internal, "error", "it failed: a file, the network, or a bug (`ulsp report`)"},
}};

std::string ticked(std::string_view word) {
    return "`" + std::string(word) + "`";
}

std::string join(std::span<const std::string_view> words, std::string_view between = ", ") {
    std::string out;
    for (const auto word : words) {
        out.append(out.empty() ? std::string_view{} : between).append(word);
    }
    return out;
}

std::vector<std::string_view> subs_of(std::string_view verb) {
    std::vector<std::string_view> out;
    for (const Command& c : commands()) {
        if (c.verb == verb && !c.sub.empty()) {
            out.push_back(c.sub);
        }
    }
    return out;
}

/// "did you mean `x`?", or `otherwise` when nothing is near.
std::string meant(std::string_view word, std::span<const std::string_view> known,
                  const std::string& otherwise) {
    const auto near = core::nearest(word, known);
    return near ? "did you mean " + ticked(*near) + "?" : otherwise;
}

/// What another tool calls it, or a person does: the word and what asks that here.
struct Synonym {
    std::string_view word;
    std::string_view command;
};

constexpr std::array<Synonym, 23> synonyms{{
    {"callers", "relations <symbol>"},
    {"callees", "relations <symbol>"},
    {"references", "relations <symbol>"},
    {"refs", "relations <symbol>"},
    {"usages", "relations <symbol>"},
    {"uses", "relations <symbol>"},
    {"find", "search <name>"},
    {"grep", "search <name>"},
    {"lookup", "search <name>"},
    {"query", "explore <question or names>"},
    {"ask", "explore <question or names>"},
    {"context", "explore <question or names>"},
    {"definition", "symbol <name>"},
    {"def", "symbol <name>"},
    {"show", "symbol <name>"},
    {"dependents", "impact <symbol>"},
    {"tests", "affected <file>"},
    {"reindex", "index --rebuild"},
    {"rebuild", "index --rebuild"},
    {"mcp", "serve --mcp"},
    {"lsp", "serve --lsp"},
    {"upgrade", "update"},
    {"version", "--version"},
}};

/// `args` starts with no command.
UsageError unknown_command(std::span<const std::string_view> args) {
    const std::string_view word = args.front();
    if (word == "self-update") { // its name until 0.5, refused rather than run
        return {"`self-update` is now `ulsp update`", "run `ulsp update`"};
    }
    if (const auto known = std::ranges::find(synonyms, word, &Synonym::word);
        known != synonyms.end()) {
        std::string command(known->command);
        if (const auto operand = command.find(" <");
            operand != std::string::npos && args.size() > 1) {
            command.resize(operand);
            for (const auto given : args.subspan(1)) {
                command += " " + core::shell_word(given);
            }
        }
        return {"'" + std::string(word) + "' is not a command", "that is `ulsp " + command + "`"};
    }
    if (word.starts_with('-')) {
        return {"'" + std::string(word) + "' comes before the command",
                "write the command first: `ulsp <command> " + std::string(word) + " ...`"};
    }
    std::string as_tool(word);
    std::ranges::replace(as_tool, '-', '_');
    std::vector<std::string_view> verbs;
    for (const Command& c : commands()) {
        if (c.tool == as_tool) {
            return {"'" + std::string(word) + "' is the MCP tool's name",
                    "the command is `ulsp " + c.name() + "`"};
        }
        verbs.push_back(c.verb);
    }
    return {"'" + std::string(word) + "' is not a command",
            meant(word, verbs, "`ulsp --help` lists them")};
}

/// The command `args` starts with; `next` is where its own arguments begin.
const Command& resolve(std::span<const std::string_view> args, std::size_t& next) {
    const std::string_view verb = args.front();
    const auto subs = subs_of(verb);
    next = 1;
    if (args.size() > 1) {
        if (const Command* sub = find_command(verb, args[1]); sub != nullptr && !sub->sub.empty()) {
            next = 2;
            return *sub;
        }
    }
    if (const Command* bare = find_command(verb)) {
        return *bare;
    }
    if (subs.empty()) {
        throw unknown_command(args);
    }
    const std::string problem =
        args.size() == 1 || args[1].starts_with('-')
            ? ticked(verb) + " needs to know what"
            : "'" + std::string(args[1]) + "' is not a " + std::string(verb) + " command";
    const std::string list = "one of: " + join(subs);
    throw UsageError(problem, args.size() == 1 ? list : meant(args[1], subs, list));
}

UsageError unknown_flag(const Command& command, std::string_view name) {
    std::vector<std::string_view> own{"--help"};
    for (const Flag& f : command.flags) {
        if (f.refused.empty()) {
            own.push_back(f.name);
        }
    }
    std::vector<std::string> elsewhere;
    for (const Command& c : commands()) {
        if (c.takes(name)) {
            elsewhere.push_back(ticked(c.name()));
        }
    }
    std::string otherwise = "`ulsp " + command.name() + " --help` lists its options";
    if (!elsewhere.empty() && elsewhere.size() <= 4) {
        const std::vector<std::string_view> names(elsewhere.begin(), elsewhere.end());
        otherwise = "it is an option of " + join(names);
    } else if (!name.starts_with("--")) {
        otherwise = "put -- before an operand that starts with '-'";
    }
    return {ticked(command.name()) + " has no option '" + std::string(name) + "'",
            meant(name, own, otherwise), &command};
}

void check_choice(const Command& command, const std::string& what, const std::string& given,
                  const std::vector<std::string_view>& choices) {
    if (choices.empty() || std::ranges::find(choices, given) != choices.end()) {
        return;
    }
    throw UsageError(what + " is '" + given + "'", "use one of: " + join(choices), &command);
}

std::optional<std::size_t> whole_number(std::string_view text) {
    std::size_t n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    return ec == std::errc{} && end == text.data() + text.size() ? std::optional(n) : std::nullopt;
}

void check_value(const Command& command, const Flag& flag, const std::string& given) {
    const std::string name(flag.name);
    check_choice(command, name, given, flag.choices);
    try {
        switch (flag.type) {
        case Value::none:
        case Value::text:
            return;
        case Value::path:
            if (given.empty()) {
                throw UsageError(name + " is empty",
                                 "write " + name + " " + std::string(flag.value), &command);
            }
            return;
        case Value::count: {
            const auto n = whole_number(given);
            if (!n || *n < flag.min || *n > flag.max) {
                const std::string range =
                    flag.max == SIZE_MAX
                        ? "a whole number, " + std::to_string(flag.min) + " or more"
                        : "a whole number from " + std::to_string(flag.min) + " to " +
                              std::to_string(flag.max);
                throw UsageError(name + " is '" + given + "'", "write " + range, &command);
            }
            return;
        }
        case Value::duration:
            static_cast<void>(core::parse_duration(given, name, {.zero = "never"}));
            return;
        case Value::size:
            static_cast<void>(core::parse_size(given, name));
            return;
        }
    } catch (const core::ConfigError& e) {
        throw UsageError(e.problem(), e.fix(), &command);
    }
}

/// The value of `flag` at args[i], or after its `=`; moves `i` past it.
std::string value_of(const Command& command, const Flag& flag, std::string_view after_equals,
                     bool has_equals, std::span<const std::string_view> args, std::size_t& i) {
    if (has_equals) {
        return std::string(after_equals);
    }
    const std::string name(flag.name);
    const std::string spelling = "write " + name + " " + std::string(flag.value);
    if (i + 1 >= args.size()) {
        throw UsageError(name + " needs a value", spelling, &command);
    }
    const std::string_view next = args[i + 1];
    if (command.takes(next)) {
        throw UsageError(name + " needs a value, and " + std::string(next) + " is an option",
                         spelling + ", or " + name + "=" + std::string(next) +
                             " if that is the value",
                         &command);
    }
    ++i;
    return std::string(next);
}

void check_operands(const Parsed& parsed) {
    const Command& command = *parsed.command;
    const auto& given = parsed.positional;
    const auto needed = static_cast<std::size_t>(
        std::ranges::count_if(command.operands, [](const Operand& o) { return o.required; }));
    if (given.size() < needed) {
        throw UsageError(ticked(command.name()) + " needs <" +
                             std::string(command.operands[given.size()].name) + ">",
                         std::string(command.operands[given.size()].help), &command);
    }
    const bool many = !command.operands.empty() && command.operands.back().many;
    if (!many && given.size() > command.operands.size()) {
        throw UsageError("unexpected '" + given[command.operands.size()] + "'",
                         ticked(command.name()) + " takes " +
                             (command.operands.empty() ? "no operand"
                              : command.operands.size() == 1
                                  ? "one operand"
                                  : std::to_string(command.operands.size()) + " operands") +
                             "; quote one that has a space",
                         &command);
    }
    for (std::size_t i = 0; i < given.size(); ++i) {
        const Operand& operand = command.operands[std::min(i, command.operands.size() - 1)];
        if (given[i].empty()) {
            throw UsageError("<" + std::string(operand.name) + "> is empty",
                             std::string(operand.help), &command);
        }
        check_choice(command, "<" + std::string(operand.name) + ">", given[i], operand.choices);
        if (operand.workspace && parsed.has("--root")) {
            throw UsageError("the repository is given twice: '" + given[i] + "' and --root '" +
                                 parsed.text("--root") + "'",
                             "keep one of them", &command);
        }
    }
}

/// A required flag is there, and one flag of each group of alternatives.
void check_presence(const Parsed& parsed) {
    const Command& command = *parsed.command;
    std::set<std::string_view> groups;
    for (const Flag& flag : command.flags) {
        if (flag.required && !parsed.has(flag.name)) {
            throw UsageError(ticked(command.name()) + " needs " + std::string(flag.name),
                             flag.choices.empty() ? std::string(flag.help)
                                                  : "one of: " + join(flag.choices),
                             &command);
        }
        if (flag.group.empty() || !groups.insert(flag.group).second) {
            continue;
        }
        std::vector<std::string_view> all;
        std::vector<std::string_view> given;
        for (const Flag& other : command.flags) {
            if (other.group == flag.group) {
                all.push_back(other.name);
                if (parsed.has(other.name)) {
                    given.push_back(other.name);
                }
            }
        }
        if (given.size() != 1) {
            throw UsageError(given.empty() ? ticked(command.name()) + " needs one of " + join(all)
                                           : join(given, " and ") + " exclude each other",
                             "pass exactly one of them", &command);
        }
    }
}

} // namespace

std::span<const ExitCode> exit_codes() noexcept {
    return codes;
}

std::string_view status_name(Exit exit) noexcept {
    return codes.at(static_cast<std::size_t>(exit)).status;
}

std::string Command::name() const {
    return std::string(verb) + (sub.empty() ? "" : " " + std::string(sub));
}

const Flag* Command::flag(std::string_view wanted) const noexcept {
    const auto it = std::ranges::find(flags, wanted, &Flag::name);
    return it == flags.end() ? nullptr : &*it;
}

bool Command::takes(std::string_view wanted) const noexcept {
    const Flag* const found = flag(wanted);
    return found != nullptr && found->refused.empty();
}

std::span<const Command> commands() {
    static const std::vector<Command> table = [] {
        std::vector<Command> all;
        for (auto&& part : {rows::question_commands(), rows::index_commands(),
                            rows::check_commands(), rows::setup_commands()}) {
            all.insert(all.end(), part.begin(), part.end());
        }
        return all;
    }();
    return table;
}

const Command* find_command(std::string_view verb, std::string_view sub) noexcept {
    const auto table = commands();
    const auto it = std::ranges::find_if(
        table, [&](const Command& c) { return c.verb == verb && c.sub == sub; });
    return it == table.end() ? nullptr : &*it;
}

std::optional<std::string> Parsed::value(std::string_view flag) const {
    const auto it = flags.find(flag);
    return it == flags.end() || it->second.empty() ? std::nullopt
                                                   : std::optional(it->second.back());
}

std::vector<std::string> Parsed::values(std::string_view flag) const {
    const auto it = flags.find(flag);
    return it == flags.end() ? std::vector<std::string>{} : it->second;
}

std::string Parsed::text(std::string_view flag) const {
    if (auto given = value(flag)) {
        return *std::move(given);
    }
    const Flag* const row = command == nullptr ? nullptr : command->flag(flag);
    if (row == nullptr || row->fallback.empty()) {
        throw core::InvariantError("cli::Parsed::text",
                                   std::string(flag) + " was not given and has no default",
                                   "give it one in engine/src/cli/commands_*.cpp, or ask value()");
    }
    return std::string(row->fallback);
}

std::size_t Parsed::number(std::string_view flag) const {
    const std::string written = text(flag);
    if (const auto n = whole_number(written)) {
        return *n;
    }
    throw core::InvariantError("cli::Parsed::number",
                               std::string(flag) + " defaults to '" + written + "'",
                               "declare it Value::count with a number for its default");
}

Parsed parse(std::span<const std::string_view> args) {
    if (args.empty()) {
        throw UsageError("no command given",
                         "start with `ulsp init`, then ask: `ulsp explore <question or names>`; "
                         "`ulsp install --client claude` gives it to an agent, and `ulsp --help` "
                         "lists every command");
    }
    Parsed parsed;
    if (args.front() == "--help" || args.front() == "-h") {
        parsed.help = true;
        return parsed;
    }
    // `ulsp cache --help`: about every command of a verb that is none by itself.
    if (args.size() > 1 && (args[1] == "--help" || args[1] == "-h") &&
        find_command(args.front()) == nullptr && !subs_of(args.front()).empty()) {
        parsed.help = true;
        parsed.topic = args.front();
        return parsed;
    }
    std::size_t i = 0;
    const Command& command = resolve(args, i);
    parsed.command = &command;
    parsed.topic = command.name();
    for (bool flags_done = false; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (flags_done || !arg.starts_with('-') || arg == "-") {
            parsed.positional.emplace_back(arg);
            continue;
        }
        if (arg == "--") {
            flags_done = true;
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            parsed.help = true;
            return parsed;
        }
        const auto equals = arg.find('=');
        const std::string_view name = arg.substr(0, equals);
        const Flag* const flag = command.flag(name);
        if (flag == nullptr) {
            throw unknown_flag(command, name);
        }
        if (!flag->refused.empty()) {
            throw UsageError(ticked(command.name()) + " does not take " + std::string(name),
                             std::string(flag->refused), &command);
        }
        if (flag->type == Value::none) {
            if (equals != std::string_view::npos) {
                throw UsageError(std::string(name) + " takes no value",
                                 "write " + std::string(name) + " alone", &command);
            }
            parsed.flags.try_emplace(std::string(name));
            continue;
        }
        const bool has_equals = equals != std::string_view::npos;
        std::string value =
            value_of(command, *flag, has_equals ? arg.substr(equals + 1) : "", has_equals, args, i);
        check_value(command, *flag, value);
        auto& given = parsed.flags[std::string(name)];
        if (!given.empty() && !flag->repeatable) {
            throw UsageError(std::string(name) + " is given twice: '" + given.back() + "' and '" +
                                 value + "'",
                             "keep one of them", &command);
        }
        given.push_back(std::move(value));
    }
    if (command.verb == "help") {
        parsed.help = true;
        parsed.topic.clear();
        for (const auto& word : parsed.positional) {
            parsed.topic += (parsed.topic.empty() ? "" : " ") + word;
        }
        return parsed;
    }
    check_operands(parsed);
    check_presence(parsed);
    return parsed;
}

} // namespace ulsp::cli
