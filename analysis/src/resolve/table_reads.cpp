#include "table_reads.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {
namespace {

constexpr std::string_view kBetweenParts = ".:\\#/";

/// No part of a name stands behind another in `text`: `open`, `/`, `operator /`, Rust's `r#match`,
/// not `Till.open`.
bool one_part(std::string_view text) {
    text.remove_prefix(text.starts_with("r#") ? 2 : 0);
    const auto cut = text.find_first_of(kBetweenParts, text.find_first_not_of(kBetweenParts));
    return cut == std::string_view::npos ||
           text.find_first_not_of(kBetweenParts, cut) == std::string_view::npos;
}

/// Whether whoever asked for `consulted` is told when `name` comes or goes: by it, or by the last
/// part of it (`open` of `Shop::Till.open`, and not `Till.open`).
bool is_told(std::string_view name, std::span<const Sid> consulted, StringPool& strings) {
    for (auto part = name;;) {
        const auto sid =
            part.size() == name.size() || one_part(part) ? strings.find(part) : std::nullopt;
        if (sid && std::ranges::binary_search(consulted, *sid)) {
            return true;
        }
        const auto cut = part.find_first_of(kBetweenParts);
        if (cut == std::string_view::npos) {
            return false;
        }
        part.remove_prefix(cut + 1);
    }
}

} // namespace

TableReads::For::For(TableReads& reads, FileId file) : reads_(reads) {
    if constexpr (on) {
        reads_.now_ = &reads_.of_[file];
    }
}

TableReads::For::~For() {
    reads_.now_ = nullptr;
}

void TableReads::check(FileId file, std::string_view path, std::span<const Sid> consulted,
                       StringPool& strings) {
    now_ = nullptr;
    const auto read = of_.extract(file);
    if (read.empty()) {
        return;
    }
    for (const auto& [name, table] : read.mapped()) {
        if (const auto text = strings.str(name); !is_told(text, consulted, strings)) {
            throw core::InvariantError(
                "resolve::TableReads",
                "'" + std::string(path) + "' looked '" + std::string(text) + "' up in " +
                    std::string(table) + " and is not noted as one that asked for it",
                "consult() the name where the table is read: when a definition of it comes or "
                "goes, the file is not resolved again");
        }
    }
}

} // namespace ulsp::analysis::resolve
