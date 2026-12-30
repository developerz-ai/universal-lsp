#include "engine/index/unread_files.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <tuple>

namespace ulsp::indexer {

bool records_calls(const analysis::parse::Language& language) {
    constexpr std::string_view capture = "@reference.call";
    const auto& queries = language.sources();
    return queries.tags.find(capture) != std::string_view::npos ||
           queries.facts.find(capture) != std::string_view::npos;
}

bool holds_code(std::span<const RecordPtr> indexed,
                const analysis::parse::LanguageRegistry& languages) {
    std::set<std::string_view> not_code;
    return std::ranges::any_of(indexed, [&](const RecordPtr& record) {
        if (!record->extracted || not_code.contains(record->extracted->summary().language)) {
            return false;
        }
        const std::string_view id = record->extracted->summary().language;
        const auto* language = languages.find_by_name(id);
        const bool code = language != nullptr && records_calls(*language);
        if (!code) {
            not_code.insert(id);
        }
        return code;
    });
}

std::string why_unread(const FileRecord& record) {
    if (record.is_config()) {
        return {};
    }
    const Extracted& extracted = *record.extracted;
    if (!extracted.failure.empty()) {
        return "its extraction failed: " + extracted.failure;
    }
    if (!extracted.summary().unparsed) {
        return {};
    }
    using analysis::extract::SkipReason;
    switch (extracted.facts().skip) {
    case SkipReason::minified:
        return "minified, its lines are too long for source";
    case SkipReason::too_large:
        return "too large to parse";
    case SkipReason::binary:
        return "binary";
    case SkipReason::none:
        break;
    }
    return "not parsed";
}

std::vector<UnreadKind> unread_kinds(const workspace::FileTable& files,
                                     std::span<const RecordPtr> indexed) {
    std::set<std::string_view> read;
    for (const auto& record : indexed) {
        read.insert(record->path);
    }
    std::map<std::string, std::size_t, std::less<>> counts;
    for (const auto& file : files.stored()) {
        if (read.contains(file.path)) {
            continue;
        }
        const std::string_view name =
            std::string_view(file.path).substr(file.path.rfind('/') + 1); // npos + 1 is 0
        const auto dot = name.rfind('.');
        ++counts[std::string(dot == std::string_view::npos || dot == 0 ? name : name.substr(dot))];
    }
    std::vector<UnreadKind> out;
    out.reserve(counts.size());
    for (const auto& [name, count] : counts) {
        out.push_back({name, count});
    }
    std::ranges::sort(out, {}, [](const UnreadKind& kind) {
        return std::tuple(-static_cast<std::ptrdiff_t>(kind.files), std::string_view(kind.name));
    });
    return out;
}

} // namespace ulsp::indexer
