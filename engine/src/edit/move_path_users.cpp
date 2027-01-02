#include "edit/move_path_users.hpp"

#include "edit/move_spelling.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/closed_places.hpp"
#include "engine/workspace/gitignore.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <set>

namespace ulsp::edit::detail {
namespace {
namespace fs = std::filesystem;

bool ts_config(std::string_view name) {
    return name == "tsconfig.json" || name == "jsconfig.json";
}

std::string_view trim(std::string_view text) {
    const auto begin = text.find_first_not_of(" \t");
    return begin == text.npos ? std::string_view{}
                              : text.substr(begin, text.find_last_not_of(" \t") - begin + 1);
}

bool literal(std::string_view value) {
    return !value.empty() &&
           value.find_first_not_of(
               "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-/@+") ==
               value.npos;
}

bool below_or_at(std::string_view path, std::string_view base) {
    return base.empty() || path == base ||
           (path.starts_with(base) && path.substr(base.size()).starts_with('/'));
}

std::string_view shell_code(std::string_view line) {
    char quote = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\\' && quote != '\'') {
            i += i + 1 < line.size() ? 1U : 0U;
        } else if (quote != 0) {
            if (c == quote) {
                quote = 0;
            }
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '#' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t')) {
            return trim(line.substr(0, i));
        }
    }
    return line;
}

// Pattern matching is refusal evidence, not a license to narrow a rule to a single file.
bool edit_owner(PathUsers& users, const std::string& path, std::size_t line,
                std::string_view pattern, const std::string& text, std::vector<TextEdit>& edits) {
    const bool directory = pattern.ends_with('/');
    auto key = pattern;
    if (directory) {
        key.remove_suffix(1);
    }
    const bool anchored = key.starts_with('/') || key.find('/') != key.npos;
    if (key.starts_with('/')) {
        key.remove_prefix(1);
    }
    if (const auto target = joined({}, key); anchored && literal(key) && target && *target == key) {
        const auto to = users.after(key);
        if (to != key) {
            if (!literal(to)) {
                return users.refuse(path, line, "path cannot be written as a CODEOWNERS literal");
            }
            const auto offset = static_cast<std::uint32_t>(pattern.data() - text.data());
            edits.push_back({offset, offset + static_cast<std::uint32_t>(pattern.size()),
                             "/" + to + (directory ? "/" : "")});
            return true;
        }
        for (const auto& move : users.moves) {
            if (below_or_at(move.from, key) != below_or_at(move.to, key) ||
                below_or_at(key, move.to)) {
                return users.refuse(path, line, "move crosses a CODEOWNERS pattern");
            }
        }
        return true;
    }
    const auto rule = workspace::PathPattern::parse(pattern, "");
    for (const auto& move : users.moves) {
        std::error_code ec;
        const bool directory_move =
            fs::is_directory(users.root / core::path_from_utf8(move.from), ec);
        if (!rule || rule->covers(move.from) || rule->covers(move.to) || directory_move) {
            return users.refuse(path, line, "unsupported path syntax in CODEOWNERS");
        }
    }
    return true;
}

bool scan(PathUsers& users, const std::string& path, std::string text) {
    const auto name = name_of(path);
    const auto now = users.after(path);
    const bool just = name == "justfile" || name == "Justfile" || name == ".justfile";
    const bool owners = name == "CODEOWNERS";
    const auto dir = just ? directory_of(path) : std::string_view{};
    const auto new_dir = just ? directory_of(now) : std::string_view{};
    std::string_view section;
    bool directive = false;
    std::size_t directive_indent = 0;
    bool continued_shell = false;
    std::vector<TextEdit> edits;
    for (std::size_t begin = 0, number = 1; begin < text.size(); ++number) {
        if (users.stopped()) {
            return users.refuse(path, number, "path-user scan timed out");
        }
        const auto newline = text.find_first_of("\r\n", begin);
        const auto raw_line = std::string_view(text).substr(begin, newline - begin);
        const auto stripped = trim(raw_line);
        const auto line = owners || name == "setup.cfg" ? stripped : shell_code(stripped);
        const bool shell = !owners && name != "setup.cfg";
        const bool continued = shell && (continued_shell || line.ends_with('\\'));
        continued_shell = shell && line.ends_with('\\');
        begin = newline == text.npos ? text.size() : newline + 1;
        if (newline != text.npos && text[newline] == '\r' && begin < text.size() &&
            text[begin] == '\n') {
            ++begin;
        }
        if (line.empty() || line.starts_with('#') ||
            (name == "setup.cfg" && line.starts_with(';'))) {
            continue;
        }
        std::string_view value;
        if (owners) {
            if (now != path) {
                return users.refuse(path, number, "cannot preserve CODEOWNERS file selection");
            }
            if (!edit_owner(users, path, number, line.substr(0, line.find_first_of(" \t")), text,
                            edits)) {
                return false;
            }
            continue;
        } else if (name == "setup.cfg") {
            const auto indent = static_cast<std::size_t>(line.data() - raw_line.data());
            const bool continuation = directive && indent > directive_indent;
            if (!continuation) {
                directive = false;
            }
            if (!continuation && line.starts_with('[') && line.ends_with(']')) {
                section = line;
                continue;
            }
            if (const auto eq = line.find_first_of("=:"); !continuation && eq != line.npos) {
                const auto key = trim(line.substr(0, eq));
                const auto rhs = trim(line.substr(eq + 1));
                if (rhs.starts_with("file:")) {
                    directive = true;
                    value = trim(rhs.substr(5));
                } else if (section == "[options]" && key == "package_dir") {
                    directive = true;
                    if (rhs.starts_with('=')) {
                        value = trim(rhs.substr(1));
                    }
                }
            }
            if (!directive) {
                continue;
            }
            if (!continuation) {
                directive_indent = indent;
            }
        } else if (just && (line.starts_with("import ") || line.starts_with("import? "))) {
            const auto quoted = trim(line.substr(line.find(' ') + 1));
            if (quoted.size() > 2 && (quoted.front() == '\'' || quoted.front() == '"') &&
                quoted.back() == quoted.front()) {
                value = quoted.substr(1, quoted.size() - 2);
            }
        } else if (!just || raw_line.starts_with(' ') || raw_line.starts_with('\t')) {
            const auto colon = line.find(':');
            const auto command = just                 ? line
                                 : colon == line.npos ? std::string_view{}
                                                      : trim(line.substr(colon + 1));
            const auto space = command.find_first_of(" \t");
            const auto program = command.substr(0, space);
            if (space != command.npos &&
                (program == "node" || program == "python" || program == "python3" ||
                 program == "sh" || program == "bash")) {
                value = trim(command.substr(space));
            }
        }
        if (!continued && literal(value) && !value.starts_with('/')) {
            const auto target = joined(dir, value);
            if (target) {
                const auto to = users.after(*target);
                if (to != *target || dir != new_dir) {
                    const auto relative = relative_to(new_dir, to);
                    const auto spelling = dotted_like(value, relative);
                    if (literal(spelling)) {
                        const auto offset = static_cast<std::uint32_t>(value.data() - text.data());
                        edits.push_back(
                            {offset, offset + static_cast<std::uint32_t>(value.size()), spelling});
                        continue;
                    }
                    return users.refuse(path, number, "path cannot be written as a literal here");
                }
                continue;
            }
        }
        // Join shell quote/escape fragments only to detect a use, never to edit one.
        std::string cooked(line);
        std::erase_if(cooked, [](char c) { return c == '\'' || c == '"' || c == '\\'; });
        const bool relevant =
            (dir != new_dir && (continued || !value.empty() || line.find('/') != line.npos)) ||
            std::ranges::any_of(users.moves, [&](const PathMove& move) {
                std::string_view rest(cooked);
                // Look for explicit path components, including the fixed prefix of a glob. Do not
                // use a bare basename match as evidence for an edit.
                while (!rest.empty()) {
                    constexpr std::string_view separators = " \t{}=,:;|&()[]<>`";
                    const auto start = rest.find_first_not_of(separators);
                    if (start == rest.npos) {
                        break;
                    }
                    rest.remove_prefix(start);
                    const auto end = rest.find_first_of(separators);
                    auto token = rest.substr(0, end);
                    rest.remove_prefix(std::min(end, rest.size()));
                    const auto wildcard = token.find_first_of("*?$");
                    const bool path_token = token.find('/') != token.npos;
                    if (token.starts_with('$') && token.find('/') != token.npos) {
                        token.remove_prefix(token.find('/') + 1);
                    } else if (wildcard != token.npos) {
                        token = token.substr(0, wildcard);
                        while (token.ends_with('/')) {
                            token.remove_suffix(1);
                        }
                    }
                    if (token.starts_with('/')) {
                        token.remove_prefix(1);
                    }
                    if (token.empty() || (shell && !path_token)) {
                        continue;
                    }
                    const auto candidate = joined(dir, token);
                    if (candidate &&
                        (users.after(*candidate) != *candidate ||
                         (wildcard != token.npos && (below_or_at(move.from, *candidate) ||
                                                     below_or_at(move.to, *candidate))))) {
                        return true;
                    }
                }
                return false;
            });
        if (relevant) {
            return users.refuse(path, number, "unsupported path syntax in " + std::string(name));
        }
    }
    if (!edits.empty()) {
        users.plan.path_edits.push_back({path, std::move(text), std::move(edits)});
    }
    return true;
}
} // namespace

bool PathUsers::stopped() const {
    return sources.expired && sources.expired();
}

bool PathUsers::refuse(std::string_view path, std::size_t line, const std::string& reason) {
    plan.refusal = MoveRefusal{std::string(path) + ":" + std::to_string(line) + ": " + reason,
                               "resolve the path use or move it explicitly by hand"};
    return false;
}

std::optional<std::string> PathUsers::read(std::string_view path) {
    constexpr std::size_t budget = 64U << 20U;
    try {
        const auto relative = core::path_from_utf8(path);
        if (core::stays_beneath(root, relative) && closed_place(root, path).empty() &&
            fs::symlink_status(root / relative).type() == fs::file_type::regular) {
            auto text = sources.open_text ? sources.open_text(path) : std::nullopt;
            if (!text) {
                const auto file = core::MappedFile::open_beneath(
                    root, relative, std::pmr::new_delete_resource(),
                    std::min<std::size_t>(workspace::max_index_bytes, budget - bytes));
                if (file) {
                    text.emplace(file.value().view());
                }
            }
            if (text && text->size() <= workspace::max_index_bytes &&
                text->size() <= budget - bytes && text->find('\0') == text->npos) {
                bytes += text->size();
                return text;
            }
        }
    } catch (const core::Error&) {
        refuse(path, 1, "path user could not be read");
        return std::nullopt;
    } catch (const fs::filesystem_error&) {
        refuse(path, 1, "path user could not be inspected");
        return std::nullopt;
    }
    refuse(path, 1, "path user is unreadable, outside the workspace, or over a read bound");
    return std::nullopt;
}

void read_path_users(PathUsers& users, analysis::resolve::ProjectConfig& before,
                     analysis::resolve::ProjectConfig& after) {
    std::set<std::string> paths;
    std::error_code ec;
    std::size_t visited = 0;
    // The index reports unreadable directories through the shared refusal and keep channels.
    for (fs::recursive_directory_iterator
             it(users.root, fs::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        const auto relative = it->path().lexically_relative(users.root);
        const auto path = core::path_to_utf8(relative);
        if (++visited > 200'000 || users.stopped()) {
            users.refuse(".", 1, "path-user discovery bound reached");
            return;
        }
        const auto name = name_of(path);
        const auto type = it->symlink_status(ec).type();
        if (ec) {
            break;
        }
        if (!repository_data(path).empty() || name == "node_modules" ||
            name.starts_with(".ulsp-")) {
            it.disable_recursion_pending();
            continue;
        }
        if (type == fs::file_type::directory &&
            (!core::stays_beneath(users.root, relative / "entry") ||
             !closed_place(users.root, path).empty())) {
            it.disable_recursion_pending();
            continue;
        }
        if (ts_config(name) || name == "justfile" || name == "Justfile" || name == ".justfile" ||
            name == "Procfile" || name == "setup.cfg" || path == "CODEOWNERS" ||
            path == ".github/CODEOWNERS" || path == "docs/CODEOWNERS") {
            paths.insert(path);
        }
    }
    if (ec) {
        users.refuse(".", 1, "cannot finish path-user discovery: " + ec.message());
        return;
    }
    std::vector<std::string> configs;
    for (const auto& path : paths) {
        if (ts_config(name_of(path))) {
            configs.push_back(path);
        } else {
            auto text = users.read(path);
            if (!text || !scan(users, path, std::move(*text))) {
                return;
            }
        }
    }
    static_cast<void>(read_ts_configs(users, configs, before, after));
}
} // namespace ulsp::edit::detail
