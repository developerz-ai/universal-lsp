// The classes that `x instanceof api.Till` names in a file of TypeScript or JavaScript. Few of its
// references are one: they are found from the word, and no name is looked around for it.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CHECKED_CLASSES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CHECKED_CLASSES_HPP

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CheckedClasses {
public:
    explicit CheckedClasses(std::string_view source);

    /// Whether `name` is such a class, `Till`, or what it is read of, `api`. Asks parse::parent_of.
    bool has(TSNode name);

private:
    void read(TSNode root);

    std::vector<std::uint32_t> words_; // each `instanceof` of the text, also in a comment
    const void* tree_ = nullptr;       // the one that `names_` are of
    std::vector<const void*> names_;   // the ids of their nodes, sorted
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CHECKED_CLASSES_HPP
