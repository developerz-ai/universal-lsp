// The plugins compiled into this binary, loaded for the grammars it has.
#ifndef ULSP_ANALYSIS_OFFICIAL_PLUGINS_HPP
#define ULSP_ANALYSIS_OFFICIAL_PLUGINS_HPP

#include "engine/plugin/manifest.hpp"

#include <memory>
#include <vector>

namespace ulsp::analysis {

/// Every official plugin. Loading runs each one's Lua and validates its tables, so the
/// callers share one load for as long as any of them holds it; after that it is freed, and
/// the next call loads again. Throws PluginError when one does not load. Thread-safe.
[[nodiscard]] std::shared_ptr<const std::vector<plugin::Plugin>> official_plugins();

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_OFFICIAL_PLUGINS_HPP
