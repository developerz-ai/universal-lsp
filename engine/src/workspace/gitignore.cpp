#include "engine/workspace/gitignore.hpp"

#include "workspace/read_text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <utility>

namespace ulsp::workspace {
namespace {

namespace fs = std::filesystem;

/// nullopt for a name that is no POSIX class: git matches nothing with it.
std::optional<bool> in_named_class(std::string_view name, char c) {
    const auto u = static_cast<unsigned char>(c);
    if (name == "alnum") {
        return std::isalnum(u) != 0;
    }
    if (name == "alpha") {
        return std::isalpha(u) != 0;
    }
    if (name == "blank") {
        return c == ' ' || c == '\t';
    }
    if (name == "cntrl") {
        return std::iscntrl(u) != 0;
    }
    if (name == "digit") {
        return std::isdigit(u) != 0;
    }
    if (name == "graph") {
        return std::isgraph(u) != 0;
    }
    if (name == "lower") {
        return std::islower(u) != 0;
    }
    if (name == "print") {
        return std::isprint(u) != 0;
    }
    if (name == "punct") {
        return std::ispunct(u) != 0;
    }
    if (name == "space") {
        return std::isspace(u) != 0;
    }
    if (name == "upper") {
        return std::isupper(u) != 0;
    }
    if (name == "xdigit") {
        return std::isxdigit(u) != 0;
    }
    return std::nullopt;
}

enum class Bracket : std::uint8_t { match, no_match, malformed };

/// `p[pi]` is '['. On return `pi` is past the closing ']'.
Bracket match_bracket(std::string_view p, std::size_t& pi, char c) {
    ++pi;
    bool negate = false;
    if (pi < p.size() && (p[pi] == '!' || p[pi] == '^')) {
        negate = true;
        ++pi;
    }
    bool matched = false;
    bool first = true;
    for (;;) {
        if (pi >= p.size()) {
            return Bracket::malformed;
        }
        char lo = p[pi];
        if (lo == ']' && !first) {
            ++pi;
            break;
        }
        first = false;
        if (lo == '[' && pi + 1 < p.size() && p[pi + 1] == ':') {
            const std::size_t end = p.find(":]", pi + 2);
            if (end == std::string_view::npos) {
                return Bracket::malformed;
            }
            const auto in_class = in_named_class(p.substr(pi + 2, end - (pi + 2)), c);
            if (!in_class) {
                return Bracket::malformed;
            }
            matched = matched || *in_class;
            pi = end + 2;
            continue;
        }
        if (lo == '\\') {
            if (++pi >= p.size()) {
                return Bracket::malformed;
            }
            lo = p[pi];
        }
        ++pi;
        char hi = lo;
        if (pi + 1 < p.size() && p[pi] == '-' && p[pi + 1] != ']') {
            hi = p[pi + 1];
            pi += 2;
            if (hi == '\\') {
                if (pi >= p.size()) {
                    return Bracket::malformed;
                }
                hi = p[pi++];
            }
        }
        // git tests the first character as a literal before it sees the '-':
        // a reversed range like `[z-a]` still matches 'z'.
        matched = matched || c == lo || (c >= lo && c <= hi);
    }
    return matched != negate ? Bracket::match : Bracket::no_match;
}

/// Why a match failed, so a `*` before it knows whether trying again further on
/// can help. Without the two `out_of_*` answers every star retries every
/// position of every later star: a `.gitignore` line like `*a*a*a*a*a*b` then
/// takes longer than the process lives.
enum class Wild : std::uint8_t {
    match,
    no_match,
    out_of_segment, // no `*` helps, it cannot cross '/'; an earlier `**/` may
    out_of_text,    // nothing helps: starting later only leaves less text
};

Wild match_from(std::string_view p, std::size_t pi, std::string_view t, std::size_t ti) {
    while (pi < p.size()) {
        const char c = p[pi];
        if (c == '*') {
            const std::size_t run = pi;
            while (pi < p.size() && p[pi] == '*') {
                ++pi;
            }
            // Two OR MORE stars that are a whole path segment (`a/***/b` too).
            const bool globstar = pi - run >= 2 && (run == 0 || p[run - 1] == '/') &&
                                  (pi == p.size() || p[pi] == '/');
            if (globstar) {
                if (pi == p.size()) {
                    return Wild::match;
                }
                // "**/": zero or more whole directories, and so is a run of them: one call, not
                // each.
                for (std::size_t end = pi; end != std::string_view::npos && p[end] == '/';) {
                    pi = end;
                    end = p.substr(pi, 3) == "/**" ? p.find_first_not_of('*', pi + 1)
                                                   : std::string_view::npos;
                }
                for (std::size_t j = ti; j != std::string_view::npos;) {
                    const Wild rest = match_from(p, pi + 1, t, j);
                    if (rest == Wild::match || rest == Wild::out_of_text) {
                        return rest;
                    }
                    const std::size_t slash = t.find('/', j);
                    j = slash == std::string_view::npos ? slash : slash + 1;
                }
                return Wild::out_of_text;
            }
            if (pi == p.size()) {
                return t.find('/', ti) == std::string_view::npos ? Wild::match
                                                                 : Wild::out_of_segment;
            }
            for (std::size_t j = ti; j <= t.size(); ++j) {
                const Wild rest = match_from(p, pi, t, j);
                if (rest != Wild::no_match) {
                    return rest;
                }
                if (j < t.size() && t[j] == '/') {
                    return Wild::out_of_segment;
                }
            }
            return Wild::out_of_text;
        }
        if (ti >= t.size()) {
            return Wild::out_of_text;
        }
        if (c == '?') {
            if (t[ti] == '/') {
                return Wild::no_match;
            }
        } else if (c == '[') {
            if (t[ti] == '/') {
                return Wild::no_match;
            }
            if (match_bracket(p, pi, t[ti]) != Bracket::match) {
                return Wild::no_match;
            }
            ++ti;
            continue;
        } else if (c == '\\') {
            // A backslash that ends the pattern quotes nothing: never a match.
            ++pi;
            if (pi == p.size() || p[pi] != t[ti]) {
                return Wild::no_match;
            }
        } else if (c != t[ti]) {
            return Wild::no_match;
        }
        ++pi;
        ++ti;
    }
    return ti == t.size() ? Wild::match : Wild::no_match;
}

std::string_view basename(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](char ch) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    });
    return out;
}

std::string_view trim_left(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    return s;
}

/// A git-config value: quotes removed, escapes resolved, comments and the
/// trailing blanks outside quotes dropped.
std::string config_value(std::string_view raw) {
    std::string out;
    std::size_t keep = 0; // length of `out` without trailing unquoted blanks
    bool quoted = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '"') {
            quoted = !quoted;
            keep = out.size();
            continue;
        }
        if (!quoted && (c == '#' || c == ';')) {
            break;
        }
        if (c == '\\' && i + 1 < raw.size()) {
            const char e = raw[++i];
            out.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e == 'b' ? '\b' : e);
            keep = out.size();
            continue;
        }
        out.push_back(c);
        if (quoted || (c != ' ' && c != '\t' && c != '\r')) {
            keep = out.size();
        }
    }
    out.resize(keep);
    return out;
}

/// git's trim_trailing_spaces: a backslash quotes the character after it, so
/// only a final run of spaces that no backslash quotes is dropped — `a\ ` keeps
/// its space, `a\\ ` (a quoted backslash, then a space) loses it.
std::string_view trim_trailing_spaces(std::string_view line) {
    std::size_t first_space = std::string_view::npos;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == ' ') {
            first_space = first_space == std::string_view::npos ? i : first_space;
            continue;
        }
        if (line[i] == '\\') {
            ++i;
            if (i == line.size()) {
                return line;
            }
        }
        first_space = std::string_view::npos;
    }
    return line.substr(0, first_space);
}

std::string read_or_empty(const fs::path& path) {
    return path.empty() ? std::string() : read_config_if_exists(path).value_or(std::string());
}

} // namespace

bool wildmatch(std::string_view pattern, std::string_view text) {
    return match_from(pattern, 0, text, 0) == Wild::match;
}

std::optional<PathPattern> PathPattern::parse(std::string_view line, std::string_view base) {
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    if (line.empty() || line.front() == '#') {
        return std::nullopt;
    }
    line = trim_trailing_spaces(line);
    PathPattern pattern;
    if (line.starts_with('!')) {
        pattern.negated_ = true;
        line.remove_prefix(1);
    }
    if (line.ends_with('/')) {
        pattern.dir_only_ = true;
        line.remove_suffix(1);
    }
    if (line.empty()) {
        return std::nullopt;
    }
    pattern.anchored_ = line.find('/') != std::string_view::npos;
    if (line.starts_with('/')) {
        line.remove_prefix(1);
    }
    pattern.base_ = std::string(base);
    pattern.glob_ = std::string(line);
    constexpr std::string_view special = "*?[]\\";
    const std::size_t first = line.find_first_of(special);
    pattern.head_ = std::string(line.substr(0, first));
    if (first == std::string_view::npos) {
        pattern.rest_ = Rest::literal;
        return pattern;
    }
    const std::size_t last = line.find_last_of(special);
    std::string_view tail = line.substr(last + 1);
    if (last == 0 && line[0] == '*' && tail.find('/') == std::string_view::npos) {
        pattern.rest_ = Rest::star;
    } else if (tail.starts_with('/')) {
        tail.remove_prefix(1); // "**/x" also matches "x": the slash is not in every match
    }
    pattern.tail_ = std::string(tail);
    return pattern;
}

bool PathPattern::matches(std::string_view path, bool is_dir) const {
    if ((dir_only_ && !is_dir) || !path.starts_with(base_)) {
        return false;
    }
    const std::string_view rel = path.substr(base_.size());
    const std::string_view text = anchored_ ? rel : basename(rel);
    if (!text.starts_with(head_) || !text.ends_with(tail_)) {
        return false;
    }
    switch (rest_) {
    case Rest::literal:
        return text.size() == head_.size();
    case Rest::star:
        return text.substr(0, text.size() - tail_.size()).find('/') == std::string_view::npos;
    case Rest::glob:
        break;
    }
    return wildmatch(glob_, text);
}

bool PathPattern::covers(std::string_view path) const {
    for (std::size_t slash = path.find('/'); slash != std::string_view::npos;
         slash = path.find('/', slash + 1)) {
        if (matches(path.substr(0, slash), true)) {
            return true;
        }
    }
    return matches(path, false);
}

IgnoreRules IgnoreRules::parse(std::string_view text, std::string_view base) {
    IgnoreRules rules;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        if (auto pattern = PathPattern::parse(text.substr(0, nl), base)) {
            rules.patterns_.push_back(std::move(*pattern));
        }
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
    }
    return rules;
}

std::optional<bool> IgnoreRules::match(std::string_view path, bool is_dir) const {
    for (auto it = patterns_.rbegin(); it != patterns_.rend(); ++it) {
        if (it->matches(path, is_dir)) {
            return !it->negated();
        }
    }
    return std::nullopt;
}

std::optional<bool> IgnoreLayer::verdict(std::string_view path, bool is_dir) const {
    for (const IgnoreLayer* layer = this; layer != nullptr; layer = layer->parent) {
        if (const auto v = layer->rules.match(path, is_dir)) {
            return v;
        }
    }
    return std::nullopt;
}

bool IgnoreLayer::ignored_path(std::string_view path, bool is_dir) const {
    for (std::size_t slash = path.find('/'); slash != std::string_view::npos;
         slash = path.find('/', slash + 1)) {
        if (verdict(path.substr(0, slash), true).value_or(false)) {
            return true;
        }
    }
    return verdict(path, is_dir).value_or(false);
}

const IgnoreLayer* IgnoreTree::adopt(std::unique_ptr<IgnoreLayer> layer) {
    layers_.push_back(std::move(layer));
    return layers_.back().get();
}

void IgnoreTree::set_dir(std::string dir, const IgnoreLayer* layer) {
    dirs_.insert_or_assign(std::move(dir), layer);
}

const IgnoreLayer* IgnoreTree::layer_for_dir(std::string_view dir) const {
    const auto it = dirs_.find(std::string(dir));
    return it == dirs_.end() ? nullptr : it->second;
}

GitEnv GitEnv::from_environment() {
    GitEnv env;
#if defined(_WIN32)
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    if (home != nullptr) {
        env.home = home;
    }
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && *xdg != '\0') {
        env.xdg_config_home = xdg;
    }
    return env;
}

std::optional<std::string> git_config_value(std::string_view text, std::string_view section,
                                            std::string_view key) {
    std::optional<std::string> found;
    std::string current;
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = trim_left(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        if (line.starts_with('[')) {
            const std::size_t close = line.find(']');
            if (close == std::string_view::npos) {
                current.clear();
                continue;
            }
            // `[core]` matches; `[core "sub"]` and `[core.sub]` are subsections.
            current = lower(line.substr(1, close - 1));
            line = trim_left(line.substr(close + 1));
        }
        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }
        std::size_t k = 0;
        while (k < line.size() &&
               (std::isalnum(static_cast<unsigned char>(line[k])) != 0 || line[k] == '-')) {
            ++k;
        }
        if (current != lower(section) || lower(line.substr(0, k)) != lower(key)) {
            continue;
        }
        const std::string_view rest = trim_left(line.substr(k));
        found = rest.starts_with('=') ? config_value(trim_left(rest.substr(1))) : "true";
    }
    return found;
}

const IgnoreLayer* load_base_layers(IgnoreTree& tree, const GitLayout& layout, const GitEnv& env) {
    const fs::path xdg = !env.xdg_config_home.empty() ? env.xdg_config_home
                         : env.home.empty()           ? fs::path()
                                                      : env.home / ".config";
    std::optional<std::string> excludes;
    const fs::path configs[] = {xdg.empty() ? fs::path() : xdg / "git" / "config",
                                env.home.empty() ? fs::path() : env.home / ".gitconfig",
                                layout.common_dir / "config"};
    for (const fs::path& config : configs) {
        if (auto v = git_config_value(read_or_empty(config), "core", "excludesfile")) {
            excludes = std::move(v);
        }
    }
    fs::path excludes_path;
    if (!excludes) {
        excludes_path = xdg.empty() ? fs::path() : xdg / "git" / "ignore";
    } else if (excludes->starts_with("~/")) {
        excludes_path = env.home.empty() ? fs::path() : env.home / excludes->substr(2);
    } else {
        // Relative values are relative to where git runs; for us, the work root.
        excludes_path = layout.work_root / *excludes;
    }
    const IgnoreLayer* global = tree.adopt(std::make_unique<IgnoreLayer>(
        IgnoreLayer{nullptr, IgnoreRules::parse(read_or_empty(excludes_path), "")}));
    return tree.adopt(std::make_unique<IgnoreLayer>(IgnoreLayer{
        global, IgnoreRules::parse(read_or_empty(layout.common_dir / "info" / "exclude"), "")}));
}

} // namespace ulsp::workspace
