// What the table says to a person: the overview, one command's help, its usage line.
#include "cli/help.hpp"

#include <algorithm>
#include <cstdint>
#include <set>

namespace ulsp::cli {
namespace {

std::string operand_text(const Operand& o) {
    const std::string name = std::string(o.name) + (o.many ? "..." : "");
    return o.required ? "<" + name + ">" : "[" + name + "]";
}

std::string flag_text(const Flag& f) {
    return std::string(f.name) + (f.type == Value::none ? "" : " " + std::string(f.value));
}

std::string pad(std::string text, std::size_t width) {
    text.append(text.size() < width ? width - text.size() : 1, ' ');
    return text;
}

/// `  <left>  <text>`, the text wrapped under itself.
std::string row(const std::string& left, std::size_t width, std::string_view text) {
    constexpr std::size_t line = 96;
    std::string out = "  " + pad(left, width);
    std::size_t column = out.size();
    if (left.size() >= width) {
        out += "\n" + std::string(width + 2, ' ');
        column = width + 2;
    }
    const std::size_t start = width + 2;
    while (!text.empty()) {
        const auto space = text.find(' ');
        const auto word = text.substr(0, space);
        if (column != start && column + 1 + word.size() > line) {
            out += "\n" + std::string(start, ' ');
            column = start;
        }
        if (column != start) {
            out += ' ';
            ++column;
        }
        out += word;
        column += word.size();
        text.remove_prefix(space == std::string_view::npos ? text.size() : space + 1);
    }
    while (out.ends_with(' ')) {
        out.pop_back();
    }
    return out + "\n";
}

std::string flag_help(const Flag& f) {
    std::string out(f.help);
    std::string choices;
    for (const auto c : f.choices) {
        choices.append(choices.empty() ? ": " : ", ").append(c);
    }
    out += choices;
    if (!f.fallback.empty()) {
        out += " (default: ";
        out += f.fallback;
        out += f.env.empty() ? ")" : ", or " + std::string(f.env) + ")";
    }
    return out;
}

std::string command_help(const Command& c) {
    std::string out = usage_line(c) + "\n\n" + std::string(c.summary) + "\n";
    if (!c.details.empty()) {
        out += "\n" + std::string(c.details) + "\n";
    }
    std::vector<std::pair<std::string, std::string>> rows;
    rows.reserve(c.operands.size() + c.flags.size());
    for (const Operand& o : c.operands) {
        rows.emplace_back(std::string(o.name) + (o.many ? "..." : ""), std::string(o.help));
    }
    const std::size_t operands = rows.size();
    for (const Flag& f : c.flags) {
        if (f.refused.empty()) {
            rows.emplace_back(flag_text(f), flag_help(f));
        }
    }
    std::size_t width = 0;
    for (const auto& [left, text] : rows) {
        width = std::max(width, std::min<std::size_t>(left.size(), 22) + 2);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        out += (i == 0 || i == operands ? "\n" : "") + row(rows[i].first, width, rows[i].second);
    }
    if (!c.verdict.empty()) {
        out += "\nexit 1: " + std::string(c.verdict) + "\n";
    }
    if (!c.tool.empty()) {
        out += (c.verdict.empty() ? "\n" : "") + ("MCP tool: " + std::string(c.tool)) + "\n";
    }
    for (std::size_t i = 0; i < c.examples.size(); ++i) {
        out += (i == 0 ? "\nexamples:\n  " : "  ") + std::string(c.examples[i]) + "\n";
    }
    return out;
}

std::string overview() {
    std::string out = "usage: ulsp <command> [options]\n";
    constexpr std::size_t width = 24;
    std::vector<std::string_view> groups;
    for (const Command& c : commands()) {
        if (std::ranges::find(groups, c.group) == groups.end()) {
            groups.push_back(c.group);
        }
    }
    for (const auto heading : groups) {
        out += "\n" + std::string(heading) + "\n";
        for (const Command& c : commands()) {
            if (c.group == heading) {
                out += row(c.name(), width, c.summary);
            }
        }
    }
    out += "\n`ulsp <command> --help` explains one; `ulsp --version` prints X.Y.Z.\nexit codes: ";
    for (const ExitCode& code : exit_codes()) {
        out += (code.code == Exit::ok ? "" : ", ") + std::to_string(static_cast<int>(code.code)) +
               " " + std::string(code.status);
    }
    return out + "\n";
}

} // namespace

std::string usage_line(const Command& command) {
    if (!command.usage.empty()) {
        return "usage: ulsp " + std::string(command.usage) + " [options]";
    }
    std::string out = "usage: ulsp " + command.name();
    for (const Operand& o : command.operands) {
        out += " " + operand_text(o);
    }
    std::set<std::string_view> groups;
    for (const Flag& f : command.flags) {
        if (!f.refused.empty()) {
            continue;
        }
        if (f.group.empty()) {
            out += f.required ? " " + flag_text(f) : " [" + flag_text(f) + "]";
        } else if (groups.insert(f.group).second) {
            std::string all;
            for (const Flag& other : command.flags) {
                if (other.group == f.group) {
                    all.append(all.empty() ? " " : "|").append(other.name);
                }
            }
            out += all;
        }
    }
    return out;
}

std::vector<const Command*> commands_about(std::string_view topic) {
    std::vector<const Command*> out;
    for (const Command& c : commands()) {
        if (topic.empty() || c.verb == topic || c.name() == topic) {
            out.push_back(&c);
        }
    }
    if (out.empty()) {
        // The parser words the same mistake: `ulsp help serch` as `ulsp serch`.
        const auto space = topic.find(' ');
        std::vector<std::string_view> words{topic.substr(0, space)};
        if (space != std::string_view::npos) {
            words.push_back(topic.substr(space + 1));
        }
        static_cast<void>(parse(words));
        throw UsageError("'" + std::string(topic) + "' is not a command",
                         "`ulsp --help` lists them");
    }
    return out;
}

std::string help_text(std::string_view topic) {
    if (topic.empty()) {
        return overview();
    }
    std::string out;
    for (const Command* c : commands_about(topic)) {
        out += (out.empty() ? "" : "\n") + command_help(*c);
    }
    return out;
}

void help_data(rpc::MutDoc& doc, rpc::MutVal data, std::string_view topic) {
    const auto words = [&](const std::vector<std::string_view>& all) {
        const auto list = doc.array();
        for (const auto w : all) {
            doc.push(list, doc.string(w));
        }
        return list;
    };
    const auto list = doc.array();
    for (const Command* c : commands_about(topic)) {
        const auto item = doc.object();
        doc.set(item, "name", doc.string(c->name()));
        doc.set(item, "summary", doc.string(c->summary));
        doc.set(item, "usage",
                doc.string(usage_line(*c).substr(std::string_view("usage: ").size())));
        const auto operands = doc.array();
        for (const Operand& o : c->operands) {
            const auto operand = doc.object();
            doc.set(operand, "name", doc.string(o.name));
            doc.set(operand, "help", doc.string(o.help));
            doc.set(operand, "required", doc.boolean(o.required));
            doc.set(operand, "many", doc.boolean(o.many));
            doc.set(operand, "choices", words(o.choices));
            doc.push(operands, operand);
        }
        doc.set(item, "operands", operands);
        const auto flags = doc.array();
        for (const Flag& f : c->flags) {
            if (!f.refused.empty()) {
                continue;
            }
            const auto flag = doc.object();
            doc.set(flag, "name", doc.string(f.name));
            doc.set(flag, "help", doc.string(f.help));
            doc.set(flag, "value", doc.string(f.value));
            doc.set(flag, "default", doc.string(f.fallback));
            if (f.type == Value::count) {
                doc.set(flag, "min", doc.integer(static_cast<std::int64_t>(f.min)));
                if (f.max != SIZE_MAX) {
                    doc.set(flag, "max", doc.integer(static_cast<std::int64_t>(f.max)));
                }
            }
            doc.set(flag, "choices", words(f.choices));
            doc.set(flag, "env", doc.string(f.env));
            doc.set(flag, "required", doc.boolean(f.required));
            doc.set(flag, "one_of", doc.string(f.group));
            doc.set(flag, "repeatable", doc.boolean(f.repeatable));
            doc.push(flags, flag);
        }
        doc.set(item, "flags", flags);
        doc.set(item, "exit_1", doc.string(c->verdict));
        doc.set(item, "mcp_tool", doc.string(c->tool));
        doc.set(item, "examples", words(c->examples));
        doc.push(list, item);
    }
    doc.set(data, "commands", list);
    const auto codes = doc.array();
    for (const ExitCode& code : exit_codes()) {
        const auto item = doc.object();
        doc.set(item, "code", doc.integer(static_cast<std::int64_t>(code.code)));
        doc.set(item, "status", doc.string(code.status));
        doc.set(item, "meaning", doc.string(code.meaning));
        doc.push(codes, item);
    }
    doc.set(data, "exit_codes", codes);
}

} // namespace ulsp::cli
