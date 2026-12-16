// Detection helpers for parse::LanguageRegistry: turning a path, a shebang or
// an editor modeline into the keys by which a language was claimed. Kept apart
// from the registry itself so both files stay under the source-line guard.
#include "analysis/parse/language_registry.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {
namespace {

/// Where a shebang or a modeline can sit.
constexpr std::size_t head_bytes = 4096;

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// The extensions of a base name in lower case, longest first: ".d.ts", ".ts".
std::vector<std::string> extensions_of(std::string_view base) {
    std::vector<std::string> out;
    for (auto dot = base.find('.', 1); dot != std::string_view::npos;
         dot = base.find('.', dot + 1)) {
        out.push_back(lower(base.substr(dot)));
    }
    return out;
}

// `#!/usr/bin/env -S python3 -u` -> "python3"; `#!/bin/bash` -> "bash".
std::string shebang_program(std::string_view head) {
    if (!head.starts_with("#!")) {
        return {};
    }
    auto line = head.substr(2, head.find('\n') - 2);
    std::vector<std::string_view> words;
    for (std::size_t i = 0; i < line.size();) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        const auto start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
            ++i;
        }
        if (i > start) {
            words.push_back(line.substr(start, i - start));
        }
    }
    std::size_t k = 0;
    auto base = [](std::string_view w) { return w.substr(w.rfind('/') + 1); };
    if (k < words.size() && base(words[k]) == "env") {
        ++k;
        while (k < words.size() &&
               (words[k].starts_with('-') || words[k].find('=') != std::string_view::npos)) {
            ++k;
        }
    }
    if (k >= words.size()) {
        return {};
    }
    auto program = std::string(base(words[k]));
    // python3.12 -> python3
    if (const auto dot = program.find('.');
        dot != std::string::npos && dot > 0 &&
        std::isdigit(static_cast<unsigned char>(program[dot - 1])) != 0) {
        program.resize(dot);
    }
    return program;
}

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

// vim: `vim: set ft=ruby:` / `vim: filetype=ruby`; emacs: `-*- mode: ruby -*-` / `-*- ruby -*-`.
std::string modeline_name(std::string_view head) {
    std::size_t line_start = 0;
    for (int line = 0; line < 5 && line_start < head.size(); ++line) {
        const auto end = std::min(head.find('\n', line_start), head.size());
        const auto text = head.substr(line_start, end - line_start);
        line_start = end + 1;
        if (text.find("vim:") != std::string_view::npos) {
            for (const std::string_view key : {"filetype=", "ft=", "syntax="}) {
                if (const auto at = text.find(key); at != std::string_view::npos) {
                    const auto value = text.substr(at + key.size());
                    return lower(value.substr(0, value.find_first_of(" \t:\r")));
                }
            }
        }
        if (const auto at = text.find("-*-"); at != std::string_view::npos) {
            auto body = text.substr(at + 3);
            body = body.substr(0, body.find("-*-"));
            const auto mode = body.find("mode:");
            if (mode == std::string_view::npos) {
                return lower(trim(body));
            }
            const auto value = trim(body.substr(mode + 5));
            return lower(value.substr(0, value.find_first_of(" \t;")));
        }
    }
    return {};
}

std::string lower_key(std::string_view key) {
    return lower(key);
}

} // namespace

namespace detect {

std::string normalize(std::string_view key) {
    return lower_key(key);
}

std::vector<std::string> extensions(std::string_view base) {
    return extensions_of(base);
}

std::string interpreter(std::string_view head) {
    return shebang_program(head);
}

std::string modeline(std::string_view head) {
    return modeline_name(head);
}

std::size_t head_limit() noexcept {
    return head_bytes;
}

} // namespace detect
} // namespace ulsp::analysis::parse
