#include "analysis/parse/node_parts.hpp"

#include "analysis/support/strings.hpp"

#include <cstdint>

namespace ulsp::analysis::parse {

TSFieldId field_id(const TSLanguage* grammar, std::string_view name) {
    thread_local FlatMap<const TSLanguage*, StringMap<TSFieldId>> known;
    // A file asks for thousands of one grammar. Only a new grammar moves the names of another.
    thread_local const TSLanguage* last = nullptr;
    thread_local StringMap<TSFieldId>* of_last = nullptr;
    if (of_last == nullptr || grammar != last) {
        of_last = &known[grammar];
        last = grammar;
    }
    auto& fields = *of_last;
    if (const auto it = fields.find(name); it != fields.end()) {
        return it->second;
    }
    const auto id = ts_language_field_id_for_name(grammar, name.data(),
                                                  static_cast<std::uint32_t>(name.size()));
    fields.emplace(name, id);
    return id;
}

} // namespace ulsp::analysis::parse
