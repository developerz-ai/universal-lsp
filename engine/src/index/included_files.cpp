#include "engine/index/included_files.hpp"

#include "analysis/resolve/included_text.hpp"

#include <optional>

namespace ulsp::indexer {
namespace {

std::string_view base_name(std::string_view path) {
    return path.substr(path.rfind('/') + 1); // npos + 1 is 0
}

/// Finds files by the end of their path, where a compiler is given the directory before it.
class Endings {
public:
    explicit Endings(const workspace::FileTable& files) : files_(files) {}

    /// The one file whose path ends in `ending`.
    std::optional<std::string> only(std::string_view ending) {
        if (by_name_.empty()) {
            for (auto& file : files_.stored()) {
                const std::string name(base_name(file.path));
                by_name_.emplace(name, std::move(file.path));
            }
        }
        const auto tail = "/" + std::string(ending);
        std::optional<std::string> found;
        const auto [first, last] = by_name_.equal_range(base_name(ending));
        for (auto at = first; at != last; ++at) {
            if (at->second == ending || at->second.ends_with(tail)) {
                if (found) {
                    return std::nullopt;
                }
                found = at->second;
            }
        }
        return found;
    }

private:
    const workspace::FileTable& files_;
    std::multimap<std::string, std::string, std::less<>> by_name_;
};

} // namespace

std::string IncludedFiles::language(std::string_view path) const {
    const auto known = languages_.find(path);
    return known == languages_.end() ? std::string{} : known->second;
}

std::string IncludedFiles::kept(const FileRecord& record) const {
    const auto language = record.language();
    return analysis::resolve::includes_text(language) && !registry_->claims_name(record.path)
               ? std::string(language)
               : std::string{};
}

std::set<std::string> IncludedFiles::add(std::span<const RecordPtr> records,
                                         const workspace::FileTable& files) {
    std::set<std::string> out;
    Endings endings(files);
    for (const auto& record : records) {
        if (!analysis::resolve::includes_text(record->language())) {
            continue;
        }
        const auto& facts = record->extracted->surface(); // imports, and nothing decoded for good
        for (auto& text : analysis::resolve::included_texts(record->path, facts)) {
            if (registry_->claims_name(text.ending)) {
                continue; // nearly every one
            }
            auto path = std::move(text.beside);
            const bool beside = files.find(path).has_value();
            if (auto only = beside ? std::nullopt : endings.only(text.ending)) {
                path = std::move(*only);
            }
            if (path.empty()) {
                continue;
            }
            languages_.insert_or_assign(path, facts.language);
            if (files.find(path)) {
                out.insert(std::move(path));
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
