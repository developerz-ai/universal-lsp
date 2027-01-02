#include "index/workspace_words.hpp"

#include "analysis/resolve/python_modules.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/index/unread_files.hpp"
#include "index/elixir_files.hpp"
#include "index/index_layout.hpp"
#include "index/name_subject.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace ulsp::indexer {

std::string_view speech(std::string_view language) noexcept {
    constexpr std::array<std::array<std::string_view, 8>, 7> groups{{
        {"typescript", "tsx", "javascript", "vue", "svelte", "astro", "html"},
        {"c", "cpp", "objc"},
        {"java", "kotlin", "scala"},
        {"ruby", "erb"},
        {"elixir", "erlang", "heex"},
        {"css", "scss"},
        {"lua", "luau"},
    }};
    for (const auto& group : groups) {
        if (std::ranges::find(group, language) != group.end() && !language.empty()) {
            return group.front();
        }
    }
    return language;
}

namespace {

/// What a path of Rust into its own crate begins with.
bool is_rust_root(std::string_view word) {
    return word == "crate" || word == "self" || word == "super";
}

} // namespace

bool WorkspaceWords::scope_named(std::string_view word) const {
    const auto& t = snap_.symbols();
    return std::ranges::any_of(snap_.exact(word), [&](analysis::index::Row row) {
        const auto kind = t.kind[row];
        return (kind == analysis::graph::NodeKind::module || analysis::graph::names_type(kind)) &&
               speech(t.language(row)) == speech_;
    });
}

const std::set<std::string, std::less<>>& WorkspaceWords::unread() {
    unread_read_.call([this] {
        for (const auto& record : snap_.files()) {
            if (speech(record->language()) == speech_ && !why_unread(*record).empty()) {
                const std::string_view path = record->path;
                const auto name = path.substr(path.rfind('/') + 1); // npos + 1 is 0
                unread_.insert(analysis::search::normalize(name.substr(0, name.find('.'))));
            }
        }
    });
    return unread_;
}

bool WorkspaceWords::given_by_a_path(std::string_view name, std::string_view language,
                                     bool starred) {
    // A constant of Ruby is what a file declares, whatever that is called, or the module that
    // Zeitwerk makes of a folder: `JSON` is none of a json.rb that was read.
    if (speech(language) == "ruby") {
        const auto word = analysis::search::normalize(name);
        return paths().dirs.contains(PathWords::key(word)) || unread().contains(word);
    }
    return (language != "python" || starred) && paths().spelled.contains(PathWords::key(name));
}

bool WorkspaceWords::outside_name(std::string_view name, std::string_view language, bool starred) {
    if (language == "rust") {
        if (name.starts_with('$')) {
            return false; // `$crate`, and what a macro is given may be anything
        }
        name.remove_prefix(name.starts_with("r#") ? 2 : 0); // `r#type` is called `type`
    }
    if (outside(name, language)) {
        return true;
    }
    // By speech(). `Till` of OCaml is the file till.ml, and a class of PHP has no case.
    constexpr std::array<std::string_view, 10> exact{
        "c", "csharp", "dart", "go", "java", "python", "ruby", "rust", "swift", "typescript"};
    if (std::ranges::find(exact, speech(language)) == exact.end() || name.empty() ||
        (language == "rust" && is_rust_root(name))) {
        return false;
    }
    if (speech(language) == "ruby" && (name.front() < 'A' || name.front() > 'Z')) {
        return false; // a method or a variable, and one of those may be called as a file is
    }
    const auto& t = snap_.symbols();
    const auto called = PathWords::letters(name);
    const auto called_so = [&](analysis::index::Row row) {
        const auto kind = t.kind[row];
        return PathWords::letters(t.name(row)) == called && speech(t.language(row)) == speech_ &&
               (kind == analysis::graph::NodeKind::module || analysis::graph::names_type(kind));
    };
    return !given_by_a_path(called, language, starred) &&
           std::ranges::none_of(snap_.exact(analysis::search::normalize(name)), called_so);
}

bool WorkspaceWords::inside(const std::vector<std::string>& parts) const {
    const auto& first = parts.front();
    const auto key = PathWords::key(first);
    if (first.empty() || paths_->declared.contains(key) || paths_->stems.contains(key) ||
        scope_named(first)) {
        return true; // empty: `@/x`, `~/x`, an alias
    }
    // `org.junit` under `src/main/java/org/acme`: a shared first directory only.
    return paths_->dirs.contains(key) &&
           (parts.size() == 1 || paths_->pairs.contains(PathWords::key(first + "/" + parts[1])));
}

bool WorkspaceWords::related(std::string_view a, std::string_view b) {
    std::pair<std::string, std::string> both{a, b};
    {
        const std::scoped_lock lock(related_mutex_);
        if (const auto known = related_.find(both); known != related_.end()) {
            return known->second;
        }
    }
    const bool are = related_types(snap_, a, b, speech_); // two that ask at once both find out
    const std::scoped_lock lock(related_mutex_);
    return related_.try_emplace(std::move(both), are).first->second;
}

const std::vector<HandedAlias>& WorkspaceWords::aliases_handed() {
    aliases_read_.call([this] {
        aliases_ = std::make_shared<const std::vector<HandedAlias>>(handed_aliases(snap_));
    });
    return *aliases_;
}

const PathWords& WorkspaceWords::paths() {
    read_.call([this] { paths_ = &snap_.layout().words(snap_.files(), speech_); });
    return *paths_;
}

bool WorkspaceWords::lacks(std::string_view path, const analysis::extract::FileFacts& facts,
                           std::string_view spec) {
    const auto dot = spec.find('.');
    if (facts.language != "python" || dot == 0 || dot == std::string_view::npos) {
        return false; // of `import till` nothing says that there was one
    }
    const auto file = [this](std::string_view each) -> std::optional<std::uint32_t> {
        const auto found = snap_.file_index(each);
        return found && !snap_.files()[*found]->is_config() ? found : std::nullopt;
    };
    const auto folder = [this](std::string_view each) {
        return paths().folders.contains(PathWords::key(each));
    };
    return analysis::resolve::python_package(facts, path, spec.substr(0, dot), file, folder);
}

bool WorkspaceWords::outside(std::string_view spec, std::string_view language) {
    if (spec.empty() || spec.starts_with('.') || spec.starts_with('/')) {
        return false;
    }
    const auto& modules = paths().go_modules;
    if (language == "go" && !modules.empty()) {
        return std::ranges::none_of(modules, [&](const std::string& module) {
            return spec == module || (spec.starts_with(module) && spec[module.size()] == '/');
        });
    }
    // `import static com.acme.Util.run`, PHP's `use function App\run`.
    for (const std::string_view word : {"static ", "function ", "const "}) {
        if (spec.starts_with(word)) {
            spec.remove_prefix(word.size());
        }
    }
    std::vector<std::string> parts;
    for (const auto part : spec_components(spec)) {
        parts.push_back(analysis::search::normalize(part));
    }
    if (parts.empty()) {
        return false;
    }
    if (language == "rust") {
        constexpr std::array<std::string_view, 4> standard{"std", "core", "alloc", "procmacro"};
        if (is_rust_root(parts.front())) {
            return false;
        }
        if (std::ranges::find(standard, parts.front()) != standard.end()) {
            return true;
        }
    }
    if (inside(parts) || scope_named(spec)) { // `declare module "virtual:kinds"`
        return false;
    }
    // No folder has to be called what a package of Kotlin's is.
    return !says_whole_names(language) ||
           named_whole(snap_, spec_components(spec).back(), language, spec).empty();
}

} // namespace ulsp::indexer
