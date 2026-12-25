// What a language's plugin says is started from outside the code (`entrypoints`).
#ifndef ULSP_ENGINE_SRC_INDEX_ENTRYPOINTS_HPP
#define ULSP_ENGINE_SRC_INDEX_ENTRYPOINTS_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/workspace/gitignore.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Per language id: its plugin's entrypoint file globs, compiled once.
class Entrypoints {
public:
    explicit Entrypoints(const analysis::parse::LanguageRegistry& languages)
        : languages_(languages) {}

    bool covers(std::string_view language, std::string_view path, std::string_view name) {
        return file(language, path) || function(language, name);
    }

    bool file(std::string_view language, std::string_view path) {
        return std::ranges::any_of(of(language).files, [&](const workspace::PathPattern& p) {
            return p.matches(path, false);
        });
    }

    /// The same in a repository of several projects, below the directory of one of them:
    /// `rails/app/controllers/`.
    bool file_below(std::string_view language, std::string_view path) {
        for (;;) {
            if (file(language, path)) {
                return true;
            }
            const auto slash = path.find('/');
            if (slash == std::string_view::npos) {
                return false;
            }
            path.remove_prefix(slash + 1);
        }
    }

    /// Whether nothing starts the program at `path` without its name (`entrypoints.named`).
    bool named(std::string_view language, std::string_view path) {
        return of(language).named.match(path, false).value_or(false);
    }

    /// The words that say so in the text of one.
    const std::vector<std::string>& marks(std::string_view language) { return of(language).marks; }

    bool function(std::string_view language, std::string_view name) {
        const auto& functions = of(language).functions;
        return std::ranges::find(functions, name) != functions.end();
    }

    /// The language's own decorator `name`, which hands what it stands on to nobody.
    bool private_decorator(std::string_view language, std::string_view name) {
        const auto& decorators = of(language).private_decorators;
        return std::ranges::find(decorators, name) != decorators.end();
    }

private:
    struct Rules {
        std::vector<workspace::PathPattern> files;
        std::vector<std::string> functions;
        workspace::IgnoreRules named;
        std::vector<std::string> marks;
        std::vector<std::string> private_decorators;
    };

    const Rules& of(std::string_view language) {
        if (const auto it = cache_.find(language); it != cache_.end()) {
            return it->second;
        }
        Rules rules;
        if (const auto* lang = languages_.find_by_name(language)) {
            for (const auto& glob : lang->spec().entrypoints.files) {
                if (auto p = workspace::PathPattern::parse(glob, "")) {
                    rules.files.push_back(std::move(*p));
                }
            }
            rules.functions = lang->spec().entrypoints.functions;
            for (const auto& line : lang->spec().entrypoints.named_files) {
                if (auto p = workspace::PathPattern::parse(line, "")) {
                    rules.named.add(std::move(*p));
                }
            }
            rules.marks = lang->spec().entrypoints.named_marks;
            rules.private_decorators = lang->spec().entrypoints.private_decorators;
        }
        return cache_.emplace(std::string(language), std::move(rules)).first->second;
    }

    const analysis::parse::LanguageRegistry& languages_;
    std::map<std::string, Rules, std::less<>> cache_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ENTRYPOINTS_HPP
