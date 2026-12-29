#include "analysis/resolve/whole_names.hpp"

#include "file_record.hpp"

namespace ulsp::analysis::resolve {

bool declares_import(const extract::FileFacts& facts, std::uint32_t def, std::string_view spec) {
    spec = spec.starts_with("static ") ? spec.substr(7) : spec;
    if (facts.language == "php" && spec.starts_with(detail::kPhpFunction)) {
        return php_folded(facts.str(facts.defs.qualified_name[def])) ==
               php_folded(detail::php_qualified(spec.substr(detail::kPhpFunction.size())));
    }
    if (facts.language == "php") {
        spec.remove_prefix(spec.starts_with(detail::kPhpConst) ? detail::kPhpConst.size() : 0);
        if (spec.starts_with('\\')) {
            spec.remove_prefix(1);
        }
        return facts.str(facts.defs.qualified_name[def]) == spec;
    }
    if (!facts.package.empty()) {
        if (!spec.starts_with(facts.package) || spec.size() <= facts.package.size() ||
            spec[facts.package.size()] != '.') {
            return false;
        }
        spec.remove_prefix(facts.package.size() + 1);
    }
    // `import shop.Url.Companion.of`: what a companion has is its class's here.
    constexpr std::string_view kCompanion = ".Companion.";
    if (const auto at = facts.language == "kotlin" ? spec.find(kCompanion) : std::string_view::npos;
        at != std::string_view::npos) {
        const auto name = facts.str(facts.defs.qualified_name[def]);
        return name.starts_with(spec.substr(0, at)) &&
               name.substr(at) == spec.substr(at + kCompanion.size() - 1);
    }
    // `import shop.put` of `fun Box.put()`: an extension is imported without its receiver.
    const bool extension = facts.language == "kotlin" && facts.defs.parent[def] == extract::kNone &&
                           (facts.defs.modifiers[def] & extract::modifier::receiver) != 0;
    return facts.str(extension ? facts.defs.name[def] : facts.defs.qualified_name[def]) == spec;
}

} // namespace ulsp::analysis::resolve
