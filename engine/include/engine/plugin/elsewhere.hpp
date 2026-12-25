// What the other languages of a plugin's `receivers.family` see of its files, and its
// files of theirs, where that is not what is written (`receivers.elsewhere`): languages
// that compile to the same classes name one thing by several names.
#ifndef ULSP_ENGINE_PLUGIN_ELSEWHERE_HPP
#define ULSP_ENGINE_PLUGIN_ELSEWHERE_HPP

#include <optional>
#include <string>
#include <vector>

namespace ulsp::plugin {

struct Elsewhere {
    /// A type this language calls `name`, and what the others call it.
    struct Type {
        std::string name;
        std::vector<std::string> names;
    };

    /// Ends the name of the class that holds what a file declares outside every type,
    /// after the file's own; nullopt: nobody else sees that.
    std::optional<std::string> file_class;
    /// A property `size` is their `getSize()` and `setSize(v)`, and theirs a property here.
    bool accessors = false;
    /// The fields through which they reach a type's one object.
    std::vector<std::string> instances;
    std::vector<Type> types;
};

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_ELSEWHERE_HPP
