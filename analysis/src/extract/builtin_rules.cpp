#include "builtin_rules.hpp"

#include <map>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

const ExtractionRules& builtin_rules(std::string_view language_id) {
    static const std::map<std::string, ExtractionRules, std::less<>> table = [] {
        std::map<std::string, ExtractionRules, std::less<>> t;
        t.emplace("c", detail::c_rules());
        t.emplace("cpp", detail::cpp_rules());
        t.emplace("go", detail::go_rules());
        t.emplace("java", detail::java_rules());
        t.emplace("rust", detail::rust_rules());
        t.emplace("javascript", detail::javascript_rules());
        t.emplace("typescript", detail::typescript_rules());
        t.emplace("tsx", detail::typescript_rules());
        t.emplace("python", detail::python_rules());
        t.emplace("ruby", detail::ruby_rules());
        t.emplace("lua", detail::lua_rules());
        t.emplace("markdown", detail::markdown_rules());
        return t;
    }();
    static const ExtractionRules empty;
    const auto it = table.find(language_id);
    return it == table.end() ? empty : it->second;
}

} // namespace ulsp::analysis::extract
