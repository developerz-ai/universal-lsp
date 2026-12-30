#include "table_reads.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::resolve {
namespace {

/// Whether whoever asked for `consulted` is told when `name` comes or goes: by it, or by the last
/// part of it (`open` of `Shop::Till.open`).
bool is_told(std::string_view name, std::span<const Sid> consulted, StringPool& strings) {
    for (;;) {
        const auto sid = strings.find(name);
        if (sid && std::ranges::binary_search(consulted, *sid)) {
            return true;
        }
        const auto cut = name.find_first_of(".:\\#/");
        if (cut == std::string_view::npos) {
            return false;
        }
        name.remove_prefix(cut + 1);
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
