// The methods a property is to a language that has none, and the property such methods are
// to one that has (a plugin's `receivers.elsewhere.accessors`): `size` is `getSize()` and
// `setSize(v)`, `isOpen` is `isOpen()` and `setOpen(v)`.
#ifndef ULSP_ANALYSIS_RESOLVE_ACCESSORS_HPP
#define ULSP_ANALYSIS_RESOLVE_ACCESSORS_HPP

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The properties that a method called `method` may be of: `getURL` is that of `URL` and of
/// `uRL`, `setOpen` that of `open`, `Open` and `isOpen`. None: it is spelled as no accessor.
std::vector<std::string> properties_of(std::string_view method);

/// The methods that read, or write, a property `name`: `url` is `getUrl` and `getURL`.
std::vector<std::string> getters_of(std::string_view name);
std::vector<std::string> setters_of(std::string_view name);

/// Whether a method called `method` is spelled as one that writes.
constexpr bool names_setter(std::string_view method) noexcept {
    return method.starts_with("set");
}

/// Whether `method` reads or writes `property`, by either spelling.
bool accessor_of(std::string_view method, std::string_view property);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_ACCESSORS_HPP
