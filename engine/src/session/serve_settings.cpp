#include "engine/session/serve_settings.hpp"

#include "engine/cache/sweep.hpp"
#include "engine/core/environment.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/core/units.hpp"
#include "engine/session/memory_budget.hpp"
#include "engine/session/workspace_registry.hpp"

#include <cstdlib>

namespace ulsp::session {

ServeSettings serve_settings(const std::function<const char*(const char* name)>& get) {
    const RegistryOptions defaults;
    const auto duration = [&](const char* name, std::chrono::milliseconds fallback,
                              const core::DurationRange& range) {
        const char* value = get(name);
        return value == nullptr ? fallback : core::parse_duration(value, name, range);
    };
    ServeSettings out;
    out.memory_budget = memory_budget(get("ULSP_MEMORY_BUDGET"));
    out.grace = duration("ULSP_WORKSPACE_GRACE", defaults.grace, {});
    out.idle = duration("ULSP_WORKSPACE_IDLE", defaults.idle, {});
    out.idle_exit = duration("ULSP_DAEMON_IDLE_EXIT", default_idle_exit, {.zero = "never"});
    out.cache_ttl = cache::cache_ttl_from_env(get("ULSP_CACHE_TTL"));
    out.threads = core::available_threads(get("ULSP_MAX_THREADS"));
    return out;
}

ServeSettings serve_settings_from_environment() {
    core::refuse_renamed_variables();
    return serve_settings([](const char* name) -> const char* { return std::getenv(name); });
}

} // namespace ulsp::session
