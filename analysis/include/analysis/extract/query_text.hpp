// The text of one query file, held once.
#ifndef ULSP_ANALYSIS_EXTRACT_QUERY_TEXT_HPP
#define ULSP_ANALYSIS_EXTRACT_QUERY_TEXT_HPP

#include <string>
#include <string_view>
#include <utility>

namespace ulsp::analysis::extract {

/// Its own, or a view of the copy compiled into this binary: every process
/// holds some 400 KB of official queries, and most are never compiled.
class QueryText {
public:
    QueryText() = default;

    QueryText(std::string text) : own_(std::move(text)) {}

    QueryText(const char* text) : own_(text) {}

    /// `text` lives as long as the process.
    static QueryText compiled_in(std::string_view text) {
        QueryText out;
        out.compiled_in_ = text;
        return out;
    }

    std::string_view view() const noexcept { return own_.empty() ? compiled_in_ : own_; }

    operator std::string_view() const noexcept { return view(); }

    bool empty() const noexcept { return view().empty(); }

    QueryText& operator+=(std::string_view more) {
        own_ = std::string(view()).append(more);
        return *this;
    }

    friend bool operator==(const QueryText& a, std::string_view b) noexcept {
        return a.view() == b;
    }

private:
    std::string own_;
    std::string_view compiled_in_;
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_QUERY_TEXT_HPP
