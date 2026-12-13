#include "analysis/official_plugins.hpp"

#include "analysis/grammars.hpp"
#include "engine/plugin/registry.hpp"

#include <mutex>

namespace ulsp::analysis {

std::shared_ptr<const std::vector<plugin::Plugin>> official_plugins() {
    static std::mutex mutex;
    static std::weak_ptr<const std::vector<plugin::Plugin>> shared;
    const std::scoped_lock lock(mutex);
    auto plugins = shared.lock();
    if (plugins == nullptr) {
        plugin::LoadOptions options;
        for (const auto& grammar : grammars()) {
            options.official_grammars.emplace_back(grammar.id);
        }
        plugins = std::make_shared<const std::vector<plugin::Plugin>>(
            plugin::load_official_plugins(options));
        shared = plugins;
    }
    return plugins;
}

} // namespace ulsp::analysis
