// Completion scripts, written out of the command table: verbs, then a verb's own
// commands and options, then the values an option takes. Files where nothing else fits.
#include "engine/cli/command.hpp"
#include "engine/core/shell_word.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ulsp::cli {
namespace {

struct Verb {
    std::string_view name;
    std::string_view summary;
    std::vector<const Command*> commands;
};

std::vector<Verb> verbs() {
    std::vector<Verb> out;
    for (const Command& c : commands()) {
        auto it = std::ranges::find(out, c.verb, &Verb::name);
        if (it == out.end()) {
            out.push_back({c.verb, c.summary, {}});
            it = out.end() - 1;
        }
        it->commands.push_back(&c);
    }
    return out;
}

std::string options(const Command& c) {
    std::string out;
    for (const Operand& o : c.operands) {
        for (const auto choice : o.choices) {
            out.append(choice).append(" ");
        }
    }
    for (const Flag& f : c.flags) {
        if (f.refused.empty()) {
            out.append(f.name).append(" ");
        }
    }
    return out + "--help";
}

/// "words" of one verb, before its own command is typed: those, or its options.
std::string first_words(const Verb& v) {
    std::string subs;
    std::string bare;
    for (const Command* c : v.commands) {
        if (c->sub.empty()) {
            bare = options(*c);
        } else {
            subs.append(c->sub).append(" ");
        }
    }
    return subs + (bare.empty() ? "--help" : bare);
}

/// Every option whose values are known, by name: no two commands disagree.
std::map<std::string_view, std::string> choices() {
    std::map<std::string_view, std::string> out;
    for (const Command& c : commands()) {
        for (const Flag& f : c.flags) {
            std::string words;
            for (const auto choice : f.choices) {
                words.append(words.empty() ? "" : " ").append(choice);
            }
            if (!words.empty()) {
                out.emplace(f.name, std::move(words));
            }
        }
    }
    return out;
}

/// The two nested `case`s bash and zsh share: `set` is what a branch does with its words.
std::string branches(std::string_view first, std::string_view second, std::string_view before,
                     std::string_view after) {
    const auto branch = [&](const std::string& pattern, const std::string& words) {
        return "        " + pattern + ") " + std::string(before) + words + std::string(after) +
               " ;;\n";
    };
    std::string out = "    case \"" + std::string(first) + " " + std::string(second) + "\" in\n";
    for (const Command& c : commands()) {
        if (!c.sub.empty()) {
            out += branch("'" + c.name() + "'", options(c));
        }
    }
    for (const Verb& v : verbs()) {
        out += branch("'" + std::string(v.name) + " '*", first_words(v));
    }
    return out + "    esac\n";
}

std::string bash() {
    std::string names;
    for (const Verb& v : verbs()) {
        names.append(v.name).append(" ");
    }
    std::string out =
        "# ulsp completion for bash. Install it with\n"
        "#   ulsp completions bash > ~/.local/share/bash-completion/completions/ulsp\n"
        "_ulsp() {\n"
        "    local cur=\"${COMP_WORDS[COMP_CWORD]}\" prev=\"${COMP_WORDS[COMP_CWORD-1]}\" words=\n"
        "    if [ \"$COMP_CWORD\" -eq 1 ]; then\n"
        "        COMPREPLY=($(compgen -W '" +
        names +
        "--help --version' -- \"$cur\"))\n"
        "        return\n"
        "    fi\n";
    // The word being typed is not yet the verb's command.
    out += "    local sub=\n    [ \"$COMP_CWORD\" -gt 2 ] && sub=\"${COMP_WORDS[2]}\"\n";
    out += branches("${COMP_WORDS[1]}", "$sub", "words='", "'");
    out += "    case \"$prev\" in\n";
    for (const auto& [flag, words] : choices()) {
        out += "        " + std::string(flag) + ") words='" + words + "' ;;\n";
    }
    return out + "    esac\n"
                 "    COMPREPLY=($(compgen -W \"$words\" -- \"$cur\"))\n"
                 "}\n"
                 "complete -o default -F _ulsp ulsp\n";
}

std::string zsh() {
    std::string out = "#compdef ulsp\n"
                      "# ulsp completion for zsh. Install it as `_ulsp` in a directory of $fpath.\n"
                      "_ulsp() {\n"
                      "    if (( CURRENT == 2 )); then\n"
                      "        local -a verbs=(\n";
    for (const Verb& v : verbs()) {
        std::string summary(v.summary);
        std::ranges::replace(summary, ':', ';'); // `name:summary` splits at every colon
        out += "            " + core::shell_word(std::string(v.name) + ":" + summary) + "\n";
    }
    out += "        )\n"
           "        _describe command verbs\n"
           "        return\n"
           "    fi\n"
           "    local sub=\n"
           "    (( CURRENT > 3 )) && sub=\"$words[3]\"\n"
           "    case \"$words[CURRENT-1]\" in\n";
    for (const auto& [flag, words] : choices()) {
        out += "        " + std::string(flag) + ") compadd -- " + words + "; return ;;\n";
    }
    out += "    esac\n";
    out += branches("$words[2]", "$sub", "compadd -- ", "");
    return out +
           "    _files\n"
           "}\n"
           "if [ \"$funcstack[1]\" = _ulsp ]; then _ulsp \"$@\"; else compdef _ulsp ulsp; fi\n";
}

/// A fish single-quoted string: only a quote and a backslash are special in it.
std::string fish_word(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "'";
}

std::string fish() {
    std::string out = "# ulsp completion for fish. Install it with\n"
                      "#   ulsp completions fish > ~/.config/fish/completions/ulsp.fish\n";
    for (const Verb& v : verbs()) {
        out += "complete -c ulsp -f -n __fish_use_subcommand -a " + std::string(v.name) + " -d " +
               fish_word(v.summary) + "\n";
        std::string subs;
        for (const Command* c : v.commands) {
            subs.append(c->sub.empty() ? "" : " ").append(c->sub);
        }
        const std::string seen = "__fish_seen_subcommand_from " + std::string(v.name);
        for (const Command* c : v.commands) {
            std::string when = seen;
            if (!c->sub.empty()) {
                std::string none_yet = seen;
                none_yet.append("; and not __fish_seen_subcommand_from").append(subs);
                out.append("complete -c ulsp -f -n ")
                    .append(fish_word(none_yet))
                    .append(" -a ")
                    .append(c->sub)
                    .append(" -d ")
                    .append(fish_word(c->summary))
                    .append("\n");
                when += "; and __fish_seen_subcommand_from " + std::string(c->sub);
            }
            for (const Flag& f : c->flags) {
                if (!f.refused.empty()) {
                    continue;
                }
                std::string words;
                for (const auto choice : f.choices) {
                    words.append(words.empty() ? "" : " ").append(choice);
                }
                out += "complete -c ulsp -n " + fish_word(when) + " -l " +
                       std::string(f.name.substr(2)) + (f.type == Value::none ? "" : " -r") +
                       (words.empty() ? "" : " -f -a " + fish_word(words)) + " -d " +
                       fish_word(f.help) + "\n";
            }
        }
    }
    return out;
}

} // namespace

std::string completions(std::string_view shell) {
    if (shell == "bash") {
        return bash();
    }
    if (shell == "zsh") {
        return zsh();
    }
    if (shell == "fish") {
        return fish();
    }
    throw core::InvariantError("cli::completions", "no script for '" + std::string(shell) + "'",
                               "the operand's choices in commands_setup.cpp name one more shell "
                               "than completions.cpp writes");
}

} // namespace ulsp::cli
