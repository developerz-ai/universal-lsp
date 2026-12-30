// What is indexed and what is not: Config's one decision (docs/engine/config.md, "How a
// path is decided").
#include "engine/workspace/config.hpp"
#include "engine/workspace/defaults.hpp"

namespace ulsp::workspace {
namespace {

/// `path` spelled as a gitignore pattern that matches it and nothing else.
std::string exact_pattern(std::string_view path) {
    std::string out;
    for (const char c : path) {
        if (std::string_view("*?[\\").find(c) != std::string_view::npos) {
            out += '\\';
        }
        out += c;
    }
    return out;
}

/// The entry that brings back what the `.gitattributes` pattern `text` covers. A whole
/// directory by its name: what git ignores in it then stays out.
std::string without_declaration(const std::string& text) {
    const std::size_t glob = text.find('*');
    if (glob != std::string::npos && glob > 1 && text[glob - 1] == '/' &&
        text.find_first_not_of("*/", glob) == std::string::npos) {
        return "!" + text.substr(0, glob);
    }
    return "!" + text;
}

/// `fn` is true for a directory above `path`.
template <class Fn>
bool any_parent(std::string_view path, const Fn& fn) {
    for (std::size_t slash = path.find('/'); slash != std::string_view::npos;
         slash = path.find('/', slash + 1)) {
        if (fn(path.substr(0, slash))) {
            return true;
        }
    }
    return false;
}

/// Mix keeps the packages it fetches in `deps/` beside `mix.exs`: a dependency directory
/// even where it was committed.
bool fetched_by_mix(const TrackedFiles& tracked, std::string_view path) {
    constexpr std::string_view name = "deps";
    if (!path.ends_with(name)) {
        return false;
    }
    const std::string_view parent = path.substr(0, path.size() - name.size());
    return (parent.empty() || parent.ends_with('/')) &&
           tracked.contains(std::string(parent) + "mix.exs");
}

} // namespace

const Config::Declared* Config::declared(std::string_view path, bool is_dir) const {
    for (auto it = declared_.rbegin(); it != declared_.rend(); ++it) {
        if (it->pattern.matches(path, is_dir)) {
            return &*it;
        }
    }
    return nullptr;
}

bool Config::brought_back(std::string_view path) const {
    return any_parent(
        path, [this](std::string_view dir) { return !exclude_.match(dir, true).value_or(true); });
}

bool Config::named_as_other(const TrackedFiles& tracked, std::string_view path) const {
    if (tools_.match(path, true)) {
        return true;
    }
    if (tracked.submodule(path)) {
        // `extern/CMakeLists.txt` is the user's; the repository cloned beside it is not.
        return any_parent(
            path, [this](std::string_view dir) { return guesses_.match(dir, true).has_value(); });
    }
    if (!guesses_.match(path, true)) {
        return false;
    }
    const std::size_t files = tracked.under(path).size();
    return files == 0 || fetched_by_mix(tracked, path) ||
           (files > max_copied_files && copies_.match(path, true));
}

bool Config::below_a_copy(std::string_view path) const {
    return any_parent(
        path, [this](std::string_view dir) { return copies_.match(dir, true).has_value(); });
}

Decision Config::decide(const IgnoreLayer* layer, const TrackedFiles& tracked,
                        std::string_view path, bool is_dir) const {
    if (const auto asked = exclude_.match(path, is_dir)) {
        return {*asked ? Verdict::ignored : Verdict::take, DecidedBy::config};
    }
    if (never_.match(path, is_dir)) {
        return {Verdict::ignored, DecidedBy::never_source};
    }
    const Declared* const line = declared(path, is_dir);
    if (line != nullptr && line->pattern.negated()) {
        return {Verdict::take, DecidedBy::attributes};
    }
    const bool git_ignores = layer != nullptr && layer->verdict(path, is_dir).value_or(false);
    // What git ignores and does not track is nobody's source: no reason to speak of it.
    const bool unknown_to_git =
        git_ignores && (is_dir ? tracked.under(path).empty() : !tracked.contains(path));
    if (unknown_to_git) {
        return {Verdict::ignored, DecidedBy::git};
    }
    if (line != nullptr && !brought_back(path)) {
        return {Verdict::left_out, DecidedBy::attributes};
    }
    if (is_dir && named_as_other(tracked, path)) {
        return {Verdict::left_out, DecidedBy::name};
    }
    return git_ignores && is_dir ? Decision{Verdict::take_tracked, DecidedBy::git} : Decision{};
}

LeftOutRule Config::left_out_rule(std::string_view path, bool is_dir) const {
    if (const Declared* const line = declared(path, is_dir); line != nullptr) {
        return {line->text, without_declaration(line->text)};
    }
    // Anchored, so that it is this directory and not every one of its name.
    return {{}, "!/" + exact_pattern(path.substr(root_prefix_.size())) + (is_dir ? "/" : "")};
}

} // namespace ulsp::workspace
