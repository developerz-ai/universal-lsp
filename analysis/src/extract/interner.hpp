// Interns strings into a FileFacts string table: one copy per distinct text.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_INTERNER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_INTERNER_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ulsp::analysis::extract::detail {

struct ViewHash {
    using is_transparent = void;

    std::size_t operator()(std::string_view s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

class Interner {
public:
    Interner(std::string& out, std::pmr::memory_resource* scratch) : out_(out), map_(scratch) {}

    StrRef operator()(std::string_view s) {
        if (s.empty()) {
            return {};
        }
        if (const auto it = map_.find(s); it != map_.end()) {
            return it->second;
        }
        const StrRef ref{static_cast<std::uint32_t>(out_.size()),
                         static_cast<std::uint32_t>(s.size())};
        out_.append(s);
        map_.emplace(std::pmr::string(s, map_.get_allocator()), ref);
        return ref;
    }

private:
    std::string& out_;
    std::pmr::unordered_map<std::pmr::string, StrRef, ViewHash, std::equal_to<>> map_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_INTERNER_HPP
