#include "engine/plugin/registry.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace ulsp::analysis::resolve {

/// Installed by `set_callback_resolver` in analysis/src/resolve/imports.cpp.
/// Declared here because the setter is a private analysis seam: no C++ type
/// crosses the library boundary and no analysis header is added to engine.
using CallbackResolver = std::function<std::vector<std::string>(
    std::string_view language, std::string_view importer, std::string_view spec,
    std::span<const std::string> bound, const plugin::CallbackRef& callback)>;
void set_callback_resolver(CallbackResolver invoke);

} // namespace ulsp::analysis::resolve

namespace ulsp::plugin {
namespace {

constexpr std::string_view seam = "plugin::Registry";

std::uint64_t next_registry_id() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

/// This thread's Lua state, loaded with the plugins of the registry it last served.
struct ThreadPlugins {
    std::uint64_t registry = 0;
    std::unique_ptr<LuaState> state;
    std::vector<std::vector<int>> refs; // [plugin][slot]
};

ThreadPlugins& bound_state(std::uint64_t registry, const Budget& budget,
                           std::span<const Plugin> plugins) {
    thread_local ThreadPlugins current;
    if (current.registry == registry) {
        return current;
    }
    current = ThreadPlugins{};
    auto state = std::make_unique<LuaState>(budget);
    std::vector<std::vector<int>> refs;
    refs.reserve(plugins.size());
    for (const Plugin& p : plugins) {
        refs.push_back(state->pin(p.source, p.origin + "/plugin.lua", p.callbacks));
    }
    current =
        ThreadPlugins{.registry = registry, .state = std::move(state), .refs = std::move(refs)};
    return current;
}

std::vector<Plugin> unique_names(std::vector<Plugin> plugins) {
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (plugins[i].manifest.name == plugins[j].manifest.name) {
                throw core::PluginError(std::string(seam),
                                        "two plugins are named \"" + plugins[i].manifest.name +
                                            "\": " + plugins[j].origin + " and " +
                                            plugins[i].origin,
                                        "load one of them; plugin names are unique");
            }
        }
    }
    return plugins;
}

std::vector<std::string> counter_names(std::span<const Plugin> plugins) {
    std::vector<std::string> names;
    for (const Plugin& p : plugins) {
        for (const std::string_view counter : {"calls", "budget_exceeded", "errors"}) {
            names.push_back("plugin." + p.manifest.name + "." + std::string(counter));
        }
    }
    return names;
}

/// Live registries by plugin name, for the callback bridge. The entries are
/// weak: the shared LanguageRegistry built beside a Registry (and the DocViews
/// pointing into it) own the strong reference. A reload publishes a new entry
/// under the same name; stale entries cannot win because an expired weak_ptr is
/// skipped before a live one is chosen.
using RegistryMap = std::unordered_map<std::string, std::weak_ptr<const Registry>>;

std::mutex& callback_mutex() {
    static std::mutex mutex;
    return mutex;
}

RegistryMap& callback_registries() {
    static RegistryMap by_name;
    return by_name;
}

std::string_view file_name(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/// "#!/usr/bin/env -S lua5.4 -e" → "lua5.4"; "" when there is no interpreter.
std::string_view interpreter(std::string_view line) {
    if (!line.starts_with("#!")) {
        return {};
    }
    line.remove_prefix(2);
    std::vector<std::string_view> words;
    std::size_t i = 0;
    while (i < line.size()) {
        const auto start = line.find_first_not_of(" \t\r", i);
        if (start == std::string_view::npos) {
            break;
        }
        const auto end = std::min(line.find_first_of(" \t\r", start), line.size());
        words.push_back(line.substr(start, end - start));
        i = end;
    }
    if (words.empty()) {
        return {};
    }
    std::string_view program = file_name(words[0]);
    if (program == "env") {
        const auto it = std::find_if(words.begin() + 1, words.end(),
                                     [](std::string_view w) { return !w.starts_with('-'); });
        return it == words.end() ? std::string_view{} : file_name(*it);
    }
    return program;
}

/// "lua" matches "lua", "lua5.4", "python3" matches "python3.12".
bool shebang_matches(std::string_view name, std::string_view interp) {
    return interp.starts_with(name) &&
           std::all_of(interp.begin() + static_cast<std::ptrdiff_t>(name.size()), interp.end(),
                       [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
}

} // namespace

Registry::Registry(std::vector<Plugin> plugins, const Budget& budget)
    : id_(next_registry_id()), budget_(budget), plugins_(unique_names(std::move(plugins))),
      metrics_(counter_names(plugins_)) {
    for (std::uint32_t p = 0; p < plugins_.size(); ++p) {
        const Plugin& plugin = plugins_[p];
        counters_.push_back(
            {metrics_.counter("plugin." + plugin.manifest.name + ".calls"),
             metrics_.counter("plugin." + plugin.manifest.name + ".budget_exceeded"),
             metrics_.counter("plugin." + plugin.manifest.name + ".errors")});
        for (std::uint32_t l = 0; l < plugin.manifest.languages.size(); ++l) {
            const LanguageSpec& lang = plugin.manifest.languages[l];
            const Location where{.plugin = p, .language = l};
            claim(by_id_, lang.id, where, "language id");
            for (const std::string& name : lang.filenames) {
                claim(by_filename_, name, where, "file name");
            }
            for (const std::string& ext : lang.extensions) {
                claim(by_extension_, ext, where, "extension");
            }
            for (const std::string& ext : lang.shared_extensions) {
                claim(by_shared_extension_, ext, where, "shared_extensions");
            }
            for (const std::string& interp : lang.shebangs) {
                by_shebang_.emplace_back(interp, where);
            }
        }
    }
}

void Registry::claim(std::map<std::string, Location, std::less<>>& index, const std::string& key,
                     Location where, std::string_view what) {
    const auto [it, inserted] = index.emplace(key, where);
    if (!inserted) {
        const Plugin& first = plugins_[it->second.plugin];
        const Plugin& second = plugins_[where.plugin];
        throw core::PluginError(std::string(seam),
                                std::string(what) + " \"" + key + "\" is claimed by both " +
                                    first.origin + " (" + first.manifest.name + ") and " +
                                    second.origin + " (" + second.manifest.name + ")",
                                "keep one plugin per " + std::string(what));
    }
}

std::optional<LanguageMatch> Registry::at(Location where) const {
    const Plugin& plugin = plugins_[where.plugin];
    return LanguageMatch{.plugin = &plugin, .language = &plugin.manifest.languages[where.language]};
}

std::optional<LanguageMatch> Registry::for_language(std::string_view id) const {
    const auto it = by_id_.find(id);
    return it == by_id_.end() ? std::nullopt : at(it->second);
}

std::optional<LanguageMatch> Registry::for_path(std::string_view path) const {
    const std::string_view name = file_name(path);
    if (const auto it = by_filename_.find(name); it != by_filename_.end()) {
        return at(it->second);
    }
    for (std::size_t dot = name.find('.', 1); dot != std::string_view::npos;
         dot = name.find('.', dot + 1)) {
        if (const auto it = by_extension_.find(name.substr(dot)); it != by_extension_.end()) {
            return at(it->second);
        }
    }
    return std::nullopt;
}

std::optional<LanguageMatch> Registry::for_shebang(std::string_view first_line) const {
    const std::string_view interp = interpreter(first_line);
    if (interp.empty()) {
        return std::nullopt;
    }
    for (const auto& [name, where] : by_shebang_) {
        if (shebang_matches(name, interp)) {
            return at(where);
        }
    }
    return std::nullopt;
}

std::size_t Registry::index_of(const Plugin& plugin) const {
    const auto* first = plugins_.data();
    if (&plugin < first || &plugin >= first + plugins_.size()) {
        throw core::InvariantError(std::string(seam),
                                   "plugin \"" + plugin.manifest.name +
                                       "\" does not belong to this registry",
                                   "pass a Plugin obtained from this registry's lookups");
    }
    return static_cast<std::size_t>(&plugin - first);
}

core::Result<Value> Registry::call(const Plugin& plugin, CallbackRef callback,
                                   std::span<const Value> args) const {
    const std::size_t p = index_of(plugin);
    if (callback.slot >= plugin.callbacks.size()) {
        throw core::InvariantError(std::string(seam),
                                   "callback slot " + std::to_string(callback.slot) +
                                       " is out of range for plugin \"" + plugin.manifest.name +
                                       "\"",
                                   "use a CallbackRef from this plugin's compiled rules");
    }
    const auto& counters = counters_[p];
    metrics_.add(counters[0]);
    ThreadPlugins& thread = bound_state(id_, budget_, plugins_);
    auto result =
        thread.state->call(thread.refs[p][callback.slot], args,
                           plugin.manifest.name + ": " + plugin.callbacks[callback.slot].display);
    if (!result.has_value()) {
        const bool budget = result.error().code() == core::ErrorCode::budget_exceeded;
        metrics_.add(budget ? counters[1] : counters[2]);
    }
    return result;
}

void publish_callback_registry(const std::shared_ptr<const Registry>& registry) {
    {
        const std::scoped_lock lock(callback_mutex());
        auto& by_name = callback_registries();
        for (const Plugin& plugin : registry->plugins()) {
            by_name[plugin.manifest.name] = registry;
        }
    }
    // Same plugin bytes can be pinned in several workspaces: pin this registry
    // on the thread that loaded it so its own Lua state and counters are used.
    registry->warm_this_thread();
}

void install_callback_bridge() {
    analysis::resolve::set_callback_resolver([](std::string_view language,
                                                std::string_view importer, std::string_view spec,
                                                std::span<const std::string> bound,
                                                const CallbackRef& callback) {
        // A plugin's name and its language id are independent (ADR 0018):
        // search by language id, never by plugin name. Hold every live
        // registry while calling so a concurrent reload cannot free one.
        std::vector<std::shared_ptr<const Registry>> live;
        {
            const std::scoped_lock lock(callback_mutex());
            for (const auto& [plugin_name, weak] : callback_registries()) {
                if (auto strong = weak.lock()) {
                    live.push_back(std::move(strong));
                }
            }
        }
        std::vector<std::string> paths;
        for (const auto& registry : live) {
            for (const Plugin& plugin : registry->plugins()) {
                if (!std::ranges::any_of(plugin.manifest.languages, [&](const LanguageSpec& lang) {
                        return lang.id == language;
                    })) {
                    continue;
                }
                std::vector<Value> args{std::string(spec), std::string(importer),
                                        std::vector<std::string>(bound.begin(), bound.end())};
                auto result = registry->call(plugin, callback, args);
                if (!result.has_value()) {
                    continue;
                }
                if (const auto* names = std::get_if<std::vector<std::string>>(&result.value())) {
                    paths = *names;
                } else if (const auto* one = std::get_if<std::string>(&result.value())) {
                    paths = {*one};
                }
                if (!paths.empty()) {
                    return paths;
                }
            }
        }
        return paths;
    });
}

PluginStats Registry::stats(const Plugin& plugin) const {
    const auto& counters = counters_[index_of(plugin)];
    return {.calls = metrics_.read(counters[0]),
            .budget_exceeded = metrics_.read(counters[1]),
            .errors = metrics_.read(counters[2])};
}

void Registry::warm_this_thread() const {
    bound_state(id_, budget_, plugins_);
}

CheckReport check_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options) {
    std::vector<Plugin> one;
    one.push_back(load_plugin_dir(dir, options));
    const Registry registry(std::move(one), options.budget);
    registry.warm_this_thread();
    const Plugin& p = registry.plugins().front();
    CheckReport report{.name = p.manifest.name,
                       .version = p.manifest.version,
                       .languages = {},
                       .queries = {},
                       .callbacks = p.callbacks.size()};
    for (const LanguageSpec& lang : p.manifest.languages) {
        report.languages.push_back(lang.id);
    }
    for (std::size_t k = 0; k < query_kind_names.size(); ++k) {
        if (!p.manifest.queries[k].empty()) {
            report.queries.push_back(query_kind_names[k]);
        }
    }
    return report;
}

} // namespace ulsp::plugin
