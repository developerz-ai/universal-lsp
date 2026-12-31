#include "engine/render/left_out.hpp"

#include "engine/core/count.hpp"
#include "engine/index/unread_files.hpp"

#include <algorithm>
#include <cstdint>
#include <ranges>

namespace ulsp::render {

using workspace::LeftOut;
using workspace::LeftOutReport;

std::string left_out_note(const indexer::IndexStatus& status) {
    constexpr std::size_t named = 3;
    const std::size_t source = status.left_out == nullptr ? 0 : status.left_out->source();
    if (source == 0) {
        return {};
    }
    std::string out =
        std::to_string(source) + (source == 1 ? " source file git tracks is not indexed: "
                                              : " source files git tracks are not indexed: ");
    std::size_t shown = 0;
    std::size_t more = 0;
    for (const LeftOut& row : status.left_out->rows) {
        if (row.source == 0) {
            break; // sorted by it
        }
        if (shown == named) {
            ++more;
            continue;
        }
        out += (shown++ == 0 ? "" : ", ") + row.path;
    }
    return more == 0 ? out : out + ", +" + std::to_string(more) + " more";
}

std::string unreadable_note(const indexer::IndexStatus& status) {
    constexpr std::size_t named = 3;
    if (status.unreadable == nullptr) {
        return {};
    }
    const auto& paths = *status.unreadable;
    std::string out = core::counted(paths.size(), "path") + " could not be read: ";
    for (std::size_t i = 0; i < paths.size() && i < named; ++i) {
        out += (i == 0 ? "" : ", ") + paths[i].path;
    }
    return paths.size() <= named ? out
                                 : out + ", +" + std::to_string(paths.size() - named) + " more";
}

std::string left_out_lines(const LeftOutReport& report, std::string_view indent,
                           std::size_t listed) {
    std::string out;
    for (const LeftOut& row : report.rows | std::views::take(listed)) {
        out.append(indent).append(describe(row)).append(": ").append(toml_line(row)).append("\n");
    }
    if (report.rows.size() > listed) {
        out.append(indent).append("+").append(std::to_string(report.rows.size() - listed));
        out += " more\n";
    }
    if (!report.git_problem.empty()) {
        out.append(indent).append(".git/index was not read, so names alone decide: ");
        out.append(report.git_problem).append("\n");
    }
    return out;
}

void set_left_out(rpc::MutDoc& doc, rpc::MutVal object, const indexer::IndexStatus& status) {
    static const LeftOutReport none;
    const LeftOutReport& report = status.left_out == nullptr ? none : *status.left_out;
    const auto count = [&doc](rpc::MutVal into, std::string_view key, std::size_t n) {
        doc.set(into, key, doc.integer(static_cast<std::int64_t>(n)));
    };
    count(object, "left_out_source", report.source());
    const auto rows = doc.array();
    for (const LeftOut& row : report.rows | std::views::take(left_out_listed)) {
        const auto item = doc.object();
        doc.set(item, "path", doc.string(row.path));
        doc.set(item, "by", doc.string(row.declared ? "gitattributes" : "name"));
        count(item, "tracked", row.tracked);
        count(item, "source", row.source);
        doc.set(item, "bring_back", doc.string(row.bring_back));
        doc.push(rows, item);
    }
    doc.set(object, "left_out", rows);
    doc.set(object, "git_index_problem", doc.string(report.git_problem));
}

} // namespace ulsp::render
