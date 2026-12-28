#include "index/workspace_words.hpp"

#include "analysis/search/query_parse.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {
namespace {

using analysis::search::normalize;

/// The components of a spec, whatever the language joins them with.
std::vector<std::string_view> components(std::string_view spec) {
    std::vector<std::string_view> out;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= spec.size(); ++i) {
        if (i == spec.size() ||
            std::string_view("./\\: {,*").find(spec[i]) != std::string_view::npos) {
            if (i > begin) {
                out.push_back(spec.substr(begin, i - begin));
            }
            begin = i + 1;
        }
    }
    return out;
}

/// Every quoted string that follows `key` in a config document.
template <class Fn>
void quoted_after(std::string_view text, std::string_view key, Fn&& fn) {
    for (auto at = text.find(key); at != std::string_view::npos; at = text.find(key, at + 1)) {
        const auto open = text.find('"', at + key.size());
        const auto close = open == std::string_view::npos ? open : text.find('"', open + 1);
        if (close == std::string_view::npos) {
            return;
        }
        if (text.substr(at + key.size(), open - at - key.size()).find_first_not_of(" \t\r\n:=") ==
            std::string_view::npos) {
            fn(text.substr(open + 1, close - open - 1));
        }
    }
}

} // namespace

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

void WorkspaceWords::read_config(const FileRecord& record) {
    const std::string_view text = record.config;
    if (record.path.ends_with("go.mod")) {
        if (const auto at = text.find("module "); at != std::string_view::npos) {
            const auto name = text.substr(at + 7);
            go_modules_.emplace_back(name.substr(0, name.find_first_of(" \t\r\n")));
        }
        return;
    }
    const auto declare = [&](std::string_view name) {
        if (const auto parts = components(name); !parts.empty()) {
            declared_.insert(normalize(parts.front()));
        }
    };
    if (record.path.ends_with("package.json") || record.path.ends_with("composer.json")) {
        quoted_after(text, "\"name\"", declare);
    } else if (record.path.ends_with("Cargo.toml")) {
        quoted_after(text, "name", declare);
    } else if (const auto paths = text.find("\"paths\""); paths != std::string_view::npos) {
        // tsconfig.json: each alias is a key of `paths`.
        for (const auto part : components(text.substr(paths))) {
            if (part.starts_with('"')) {
                declared_.insert(normalize(part));
            }
        }
    }
}

void WorkspaceWords::read() {
    for (const auto& record : snap_.files()) {
        if (record->is_config()) {
            read_config(*record);
            continue;
        }
        if (speech(record->language()) != speech_) {
            continue;
        }
        const std::string_view path = record->path;
        std::string above;
        for (std::size_t begin = 0; begin < path.size();) {
            const auto slash = std::min(path.find('/', begin), path.size());
            const auto segment = path.substr(begin, slash - begin);
            const bool last = slash == path.size();
            std::string word = normalize(last ? segment.substr(0, segment.find('.')) : segment);
            if (!above.empty()) {
                above.append("/").append(word);
                pairs_.insert(std::move(above));
            }
            (last ? stems_ : dirs_).insert(word);
            above = std::move(word);
            begin = slash + 1;
        }
        if (path.ends_with("src/lib.rs")) {
            // A crate is called what its manifest says, whatever its directory is.
            const auto crate = path.substr(0, path.size() - std::string_view("src/lib.rs").size());
            if (const auto file = core::MappedFile::read_source_beneath(
                    root_, core::path_from_utf8(std::string(crate) + "Cargo.toml"),
                    {.max_bytes = workspace::max_index_bytes})) {
                quoted_after(file.value().view(), "name",
                             [&](std::string_view name) { declared_.insert(normalize(name)); });
            }
        }
    }
}

bool WorkspaceWords::scope_named(std::string_view word) const {
    const auto& t = snap_.symbols();
    return std::ranges::any_of(snap_.exact(word), [&](analysis::index::Row row) {
        const auto kind = t.kind[row];
        return (kind == analysis::graph::NodeKind::module || analysis::graph::names_type(kind)) &&
               speech(t.language(row)) == speech_;
    });
}

bool WorkspaceWords::inside(const std::vector<std::string>& parts) const {
    const auto& first = parts.front();
    if (first.empty() || declared_.contains(first) || stems_.contains(first) ||
        scope_named(first)) {
        return true; // empty: `@/x`, `~/x`, an alias
    }
    // `org.junit` under `src/main/java/org/acme`: a shared first directory only.
    return dirs_.contains(first) && (parts.size() == 1 || pairs_.contains(first + "/" + parts[1]));
}

bool WorkspaceWords::outside(std::string_view spec, std::string_view language) {
    if (spec.empty() || spec.starts_with('.') || spec.starts_with('/')) {
        return false;
    }
    read_.call([this] { read(); });
    if (language == "go" && !go_modules_.empty()) {
        return std::ranges::none_of(go_modules_, [&](const std::string& module) {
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
    for (const auto part : components(spec)) {
        parts.push_back(normalize(part));
    }
    if (parts.empty()) {
        return false;
    }
    if (language == "rust") {
        constexpr std::array<std::string_view, 3> own{"crate", "self", "super"};
        constexpr std::array<std::string_view, 4> standard{"std", "core", "alloc", "procmacro"};
        if (std::ranges::find(own, parts.front()) != own.end()) {
            return false;
        }
        if (std::ranges::find(standard, parts.front()) != standard.end()) {
            return true;
        }
    }
    return !inside(parts);
}

} // namespace ulsp::indexer
