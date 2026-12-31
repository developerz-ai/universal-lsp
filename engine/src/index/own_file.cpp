#include "index/own_file.hpp"

#include "analysis/extract/vocabulary.hpp"

#include <cstddef>

namespace ulsp::indexer {

namespace {

constexpr std::string_view kJava = ".java";

/// Where the name of the file at `path` begins.
std::size_t name_in(std::string_view path) {
    return path.rfind('/') + 1; // npos + 1 is 0
}

} // namespace

bool has_its_name(const analysis::extract::FileFacts& facts, std::uint32_t def,
                  std::string_view path, std::string_view ending) {
    const auto& defs = facts.defs;
    const auto around = defs.parent[def];
    return analysis::extract::names_type(defs.kind[def]) &&
           (around == analysis::extract::kNone ||
            defs.kind[around] == analysis::extract::DefKind::module) &&
           path.substr(name_in(path)) == std::string(facts.str(defs.name[def])).append(ending);
}

std::string java_file_after(const analysis::extract::FileFacts& facts, std::uint32_t def,
                            std::string_view path, std::string_view new_name) {
    if (facts.language != "java" ||
        facts.defs.visibility[def] != analysis::extract::Visibility::public_ ||
        !has_its_name(facts, def, path, kJava)) {
        return {};
    }
    return std::string(path.substr(0, name_in(path))).append(new_name).append(kJava);
}

} // namespace ulsp::indexer
