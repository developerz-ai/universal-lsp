#include "engine/render/source_block.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"

#include <algorithm>

namespace ulsp::render {

SourceFile SourceFile::read(const std::filesystem::path& root, const indexer::FileRecord& record) {
    SourceFile out;
    auto file = core::MappedFile::open(root / record.path);
    if (!file) {
        return out;
    }
    out.text_ = std::string(file.value().view());
    out.state_ = core::hash128(out.text_) == record.content ? State::fresh : State::drifted;
    out.index_lines();
    return out;
}

SourceFile SourceFile::from_text(std::string text) {
    SourceFile out;
    out.text_ = std::move(text);
    out.state_ = State::fresh;
    out.index_lines();
    return out;
}

void SourceFile::index_lines() {
    line_starts_.clear();
    if (text_.empty()) {
        return;
    }
    line_starts_.push_back(0);
    for (std::size_t i = 0; i + 1 < text_.size(); ++i) {
        if (text_[i] == '\n') {
            line_starts_.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
}

std::uint32_t SourceFile::line_start(std::uint32_t number) const {
    if (number == 0 || number > line_count()) {
        return static_cast<std::uint32_t>(text_.size());
    }
    return line_starts_[number - 1];
}

std::string_view SourceFile::line(std::uint32_t number) const {
    if (number == 0 || number > line_count()) {
        return {};
    }
    const std::size_t begin = line_starts_[number - 1];
    std::size_t end = number < line_count() ? line_starts_[number] : text_.size();
    std::string_view view(text_.data() + begin, end - begin);
    if (view.ends_with('\n')) {
        view.remove_suffix(1);
    }
    if (view.ends_with('\r')) {
        view.remove_suffix(1);
    }
    return view;
}

std::vector<LineRun> merge_runs(std::vector<LineRun> runs, std::uint32_t join_gap) {
    std::sort(runs.begin(), runs.end(), [](LineRun a, LineRun b) {
        return a.first != b.first ? a.first < b.first : a.last < b.last;
    });
    std::vector<LineRun> out;
    for (const LineRun r : runs) {
        if (!out.empty() && r.first <= out.back().last + join_gap + 1) {
            out.back().last = std::max(out.back().last, r.last);
        } else {
            out.push_back(r);
        }
    }
    return out;
}

std::string fenced(const SourceFile& file, const std::vector<LineRun>& runs, std::string_view lang,
                   std::size_t max_chars, bool& truncated) {
    std::string out = "```" + std::string(lang) + "\n";
    const std::string close = "```\n";
    // Room kept for the widest truncation line and the closing fence.
    constexpr std::size_t reserve = 64;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const std::uint32_t last = std::min(runs[r].last, file.line_count());
        if (r != 0) {
            out += "... (gap) ...\n";
        }
        for (std::uint32_t n = runs[r].first; n <= last; ++n) {
            std::string row = std::to_string(n) + "\t" + std::string(file.line(n)) + "\n";
            if (out.size() + row.size() + reserve + close.size() > max_chars) {
                truncated = true;
                out += "... (truncated: lines " + std::to_string(n) + "-" + std::to_string(last) +
                       " not shown) ...\n";
                return out + close;
            }
            out += row;
        }
    }
    return out + close;
}

} // namespace ulsp::render
