#include "analysis/parse/plugin_languages.hpp"

#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/grammars.hpp"
#include "analysis/types/rule_index.hpp"

#include <string>
#include <utility>

namespace ulsp::analysis::parse {

LanguageSpec language_spec(const plugin::Plugin& plugin, const plugin::LanguageSpec& language,
                           PluginCallbacks callbacks) {
    const Grammar* grammar = find_grammar(plugin.manifest.grammar);
    if (grammar == nullptr) {
        throw core::PluginError("parse::language_spec",
                                plugin.origin + ": grammar '" + plugin.manifest.grammar +
                                    "' is no grammar of this binary",
                                "load the plugin with LoadOptions::official_grammars set");
    }
    LanguageSpec out{
        .id = language.id,
        .grammar = grammar,
        .rules = extract::rules_from_plugin(plugin),
        .highlights = extract::query_text(plugin.manifest.query(plugin::QueryKind::highlights)),
        .origin = plugin.origin,
        .extensions = language.extensions,
        .shared_extensions = language.shared_extensions,
        .content_markers = language.content_markers,
        .file_names = language.filenames,
        .interpreters = language.shebangs,
        .aliases = language.aliases,
        .imports = plugin.rules.imports,
        .autoload = plugin.rules.autoload,
        .associations = plugin.rules.associations,
        .actions = plugin.rules.actions,
        .entrypoints = plugin.rules.entrypoints,
        .tests = plugin.rules.tests,
        .types = nullptr,
        .completion = plugin.rules.completion,
        .callbacks = std::move(callbacks),
    };
    if (plugin.rules.types) {
        // Indexed against the grammar once, here: every file of the language shares it.
        out.types = std::make_shared<const types::RuleIndex>(
            types::from_plugin(*plugin.rules.types), grammar->language);
    }
    return out;
}

void check_queries(const plugin::Plugin& plugin) {
    for (const plugin::LanguageSpec& language : plugin.manifest.languages) {
        std::vector<LanguageSpec> one;
        one.push_back(language_spec(plugin, language, {}));
        const LanguageRegistry alone(std::move(one));
        (void)alone.find(language.id)->queries();
    }
}

std::shared_ptr<const LanguageRegistry> with_plugins(const LanguageRegistry& base,
                                                     std::vector<plugin::Plugin> installed,
                                                     const plugin::Budget& budget) {
    auto plugins = std::make_shared<const plugin::Registry>(std::move(installed), budget);
    std::vector<LanguageSpec> specs;
    for (const plugin::Plugin& p : plugins->plugins()) {
        for (const plugin::LanguageSpec& language : p.manifest.languages) {
            LanguageSpec spec = language_spec(p, language, PluginCallbacks(plugins, p));
            spec.identity = p.source;
            specs.push_back(std::move(spec));
        }
    }
    return LanguageRegistry::extend(base, std::move(specs));
}

} // namespace ulsp::analysis::parse
