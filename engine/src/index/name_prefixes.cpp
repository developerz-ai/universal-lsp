// What stands before a name says where it is from: the package of a file, or what an import
// calls one. No symbol has either name, so a place behind one is told by the text.
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

/// `p1.Base` and `p1.Base.Inner`, of a file of the package `p1`; `shop.Base` too, where the
/// package is `com.acme.shop`: Scala names one from the packages around it.
bool FileNames::behind_its_package(const NameSubject& subject, std::string_view path) const {
    return std::ranges::any_of(subject.files, [&](std::uint32_t file) {
        const std::string_view package = snap_.files()[file]->extracted->surface().package;
        if (package.empty() || path.empty()) {
            return false;
        }
        const auto continues = [](std::string_view whole, std::string_view head) {
            return whole.starts_with(head) &&
                   (whole.size() == head.size() || whole[head.size()] == '.');
        };
        return continues(path, package) ||
               (package.ends_with(path) && package[package.size() - path.size() - 1] == '.');
    });
}

/// Dart's `import 'base.dart' as p1;`: an import that may bring the subject writes `name`,
/// and the facts hold no such binding.
bool FileNames::import_writes(std::string_view name, const NameSubject& subject) {
    const auto writes = [&](std::string_view statement) {
        for (auto at = statement.find(name); at != std::string_view::npos;
             at = statement.find(name, at + 1)) {
            const auto end = at + name.size();
            if ((at == 0 || !name_byte(statement[at - 1])) &&
                (end == statement.size() || !name_byte(statement[end]))) {
                return true;
            }
        }
        return false;
    };
    const auto& imports = facts_->imports;
    for (std::uint32_t i = 0; !name.empty() && i < imports.size(); ++i) {
        const auto span = imports.range[i].bytes;
        if (writes(text_.substr(span.begin, span.end - span.begin)) && brings(subject, i)) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
