#include "analysis/resolve/import_files.hpp"

#include "imports.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

std::vector<std::string_view> taken_names(const extract::FileFacts& facts, std::uint32_t row) {
    return facts.language == "python" ? python_members(facts, row) : bound_names(facts, row);
}

bool is_angled(const extract::FileFacts& facts, std::uint32_t row) {
    return std::ranges::binary_search(facts.cpp->angled, row);
}

bool is_relative(const extract::FileFacts& facts, std::uint32_t row) {
    return (facts.imports.conditional[row] & extract::Imports::kRelative) != 0;
}

bool of_pythons_library(std::string_view module) {
    return of_the_library(module);
}

bool of_the_system(std::string_view spec) {
    return detail::system_header(spec);
}

ImportFiles::ImportFiles(const parse::LanguageRegistry& languages, const ProjectConfig& config)
    : ws_(std::make_unique<Workspace>(languages, std::string{})) {
    ws_->config = config;
}

ImportFiles::~ImportFiles() = default;

void ImportFiles::add(std::string_view path) {
    ws_->files.add(path);
}

bool ImportFiles::has(std::string_view path) const {
    return ws_->files.contains(path);
}

void ImportFiles::read_autoload(std::string_view path, const extract::FileFacts& facts) {
    if (const auto file = ws_->files.find(path)) {
        ws_->autoload.set(*file, Autoload::settings_of(facts));
    }
}

NamedFiles ImportFiles::named(const ImportText& text) const {
    const auto found = resolve_import({.language = text.language,
                                       .importer = text.importer,
                                       .spec = text.spec,
                                       .bound = text.taken,
                                       .angled = text.angled,
                                       .relative = text.relative,
                                       .facts = text.facts},
                                      *ws_);
    NamedFiles out{.files = {}, .perhaps = found.perhaps && !found.targets.empty()};
    out.files.reserve(found.targets.size());
    for (const auto file : found.targets) {
        out.files.emplace_back(ws_->files.path(file));
    }
    std::ranges::sort(out.files);
    return out;
}

std::string ImportFiles::found_by_path(std::string_view path,
                                       const extract::FileFacts& facts) const {
    const auto file = ws_->files.find(path);
    if (!file) {
        return {};
    }
    const auto& defs = facts.defs;
    const auto first = [&](const auto& is_home) -> std::string {
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto name = facts.str(defs.qualified_name[d]);
            if ((extract::names_type(defs.kind[d]) || defs.kind[d] == extract::DefKind::module) &&
                is_home(name)) {
                return std::string(name);
            }
        }
        return {};
    };
    if (facts.language == "ruby") {
        learn_autoload(*ws_, facts.language);
        return first([&](std::string_view constant) {
            return ws_->autoload.home(constant, *file, *file) == Autoload::Home::autoloaded;
        });
    }
    if (facts.language == "php") {
        const auto& rules = ws_->config.psr4_for(path);
        return first([&](std::string_view type) {
            return std::ranges::any_of(rules, [&](const Psr4& rule) {
                const auto rest = detail::php_qualified(type);
                if (!rest.starts_with(rule.prefix)) {
                    return false;
                }
                std::string at(rest.substr(rule.prefix.size()));
                std::ranges::replace(at, '\\', '/');
                return paths::join(rule.dir, at + ".php") == path;
            });
        });
    }
    return {};
}

} // namespace ulsp::analysis::resolve
