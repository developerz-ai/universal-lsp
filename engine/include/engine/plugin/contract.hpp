// What a library calls a type's methods by, where nothing in the type says so
// (`receivers.contracts`): Go's `fmt.Stringer`, `toString()` of Java's `Object`.
#ifndef ULSP_ENGINE_PLUGIN_CONTRACT_HPP
#define ULSP_ENGINE_PLUGIN_CONTRACT_HPP

#include <string>
#include <vector>

namespace ulsp::plugin {

/// It is a type's that has all of `members`.
struct Contract {
    /// Who declares them, to be named.
    std::string of;
    /// Each a name, `Push`, or with the types behind it that tell it from another of the name, as
    /// Defs::parameters spells them: `String()(string)`, `equals(Object)`.
    std::vector<std::string> members;
};

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_CONTRACT_HPP
