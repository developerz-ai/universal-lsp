#include "index/implied_uses.hpp"

#include "index/file_text.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

/// Whether `path` is that of a runtime, or below a directory called like one:
/// `src/jsx/jsx-dev-runtime.ts`, `jsx-runtime/src/index.js`.
bool is_runtime(std::string_view path) {
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        const auto name = part.substr(0, part.find('.'));
        if (name == "jsx-runtime" || name == "jsx-dev-runtime") {
            return true;
        }
        path.remove_prefix(slash == std::string_view::npos ? path.size() : slash + 1);
    }
    return false;
}

/// Whether JSX can stand in the file: a `.ts` has none.
bool may_have_jsx(std::string_view path) {
    constexpr std::array<std::string_view, 5> extensions{".tsx", ".jsx", ".js", ".mjs", ".cjs"};
    return std::ranges::any_of(extensions,
                               [&](std::string_view end) { return path.ends_with(end); });
}

} // namespace

bool runs_jsx(const IndexSnapshot& snap, Row row) {
    constexpr std::array<std::string_view, 4> called{"jsx", "jsxs", "jsxDEV", "Fragment"};
    const auto& t = snap.symbols();
    return speech(t.language(row)) == speech("javascript") &&
           (std::ranges::find(called, t.name(row)) != called.end() || is_runtime(t.path(row)));
}

std::vector<std::uint32_t> files_with_jsx(const IndexSnapshot& snap,
                                          const std::filesystem::path& root,
                                          const std::function<bool()>& expired) {
    std::vector<std::uint32_t> out;
    const NameScan disk{.root = root};
    bool late = false;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const std::string& path = snap.files()[file]->path;
        if (!may_have_jsx(path)) {
            continue;
        }
        late = late || (expired && expired());
        if (!late) {
            // An element ends with one of the two, and little else in a script has them.
            const FileText text(disk, path);
            if (text.view().find("/>") == std::string_view::npos &&
                text.view().find("</") == std::string_view::npos) {
                continue;
            }
        }
        out.push_back(file);
    }
    return out;
}

bool only_loads(const IndexSnapshot& snap, const NameUse& use) {
    constexpr std::string_view word = "autoload";
    const std::string_view code = use.code;
    return code.starts_with(word) && code.size() > word.size() &&
           (code[word.size()] == ' ' || code[word.size()] == '(') &&
           speech(snap.files()[use.file]->language()) == speech("ruby");
}

} // namespace ulsp::indexer
