#include "index/file_judge.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {
namespace {

std::vector<std::string_view> spelled(const std::deque<AskedName>& asked) {
    std::vector<std::string_view> out;
    std::ranges::transform(asked, std::back_inserter(out), &AskedName::text);
    return out;
}

} // namespace

/// One file while it is read.
class FileJudge::Reading {
public:
    Reading(const FileJudge& judge, std::string_view text, JudgedFile& out)
        : j_(judge), text_(text), lines_(text), out_(out),
          own_(speech(judge.snap_.files()[out.file]->language()) == judge.pass_.group) {
        const auto& record = *judge.snap_.files()[out.file];
        if (judge.scan_.indexed_words && words_tell(judge.snap_, out.file, judge.pass_) &&
            core::hash128(text) == record.content) {
            words_ = record.extracted->beside().words;
        }
    }

    /// The place at `begin` writes `name`.
    void place(const AskedName& name, std::uint32_t begin) {
        if (name.symbols().empty() || prose(name) || j_.time_.over() ||
            (j_.scan_.settled && j_.scan_.settled(out_.file, begin))) {
            return;
        }
        if (!names_) { // read only when a word is found
            names_.emplace(j_.snap_, out_.file, text_, j_.workspace_, j_.scan_.stop);
        }
        const auto proven = own_ ? names_->in_time(std::optional<ProvenPlace>{},
                                                   [&] { return names_->proven(name, begin); })
                                 : std::nullopt;
        const auto few = proven ? name.concerned(*proven) : std::nullopt;
        std::optional<NameUse> use; // the same for each of them
        for (const auto symbol : few ? std::span(*few) : std::span(name.symbols())) {
            if (!done_with(symbol)) {
                judge(symbol, name.text(), begin, use);
            }
        }
    }

private:
    /// Whether the file has the name in comments and sentences alone, as its indexed words say: no
    /// place there means anything, and nothing has to be read to tell.
    bool prose(const AskedName& name) {
        if (words_.empty()) {
            return false; // nothing is known of it
        }
        const auto [known, fresh] = prose_.try_emplace(&name, false);
        if (fresh) {
            known->second = !analysis::extract::may_have(words_, name.text());
        }
        return known->second;
    }

    bool done_with(std::size_t symbol) const {
        if (j_.symbols_.uses[symbol].more || j_.ended_before(symbol, out_.file)) {
            return true;
        }
        const auto here = counted_.find(symbol);
        return here != counted_.end() &&
               here->second + counted(j_.scan_, j_.symbols_.uses[symbol]) == j_.scan_.limit;
    }

    void judge(std::size_t symbol, std::string_view name, std::uint32_t begin,
               std::optional<NameUse>& use) {
        const NameSubject& subject = *j_.symbols_.subjects[symbol];
        const bool attribute = name == subject.attribute;
        if (names_->unread() ? attribute : names_->is_attribute(subject, begin) != attribute) {
            return; // its other name is found there too
        }
        const auto end = begin + static_cast<std::uint32_t>(name.size());
        const auto told = names_->in_time(std::optional(NameVerdict::open), [&] {
            auto by_facts = names_->by_facts(subject, begin);
            if (!by_facts && j_.scan_.imports_told && names_->told_by_a_use(subject, begin, end)) {
                by_facts = NameVerdict::known;
            }
            return by_facts || !names_->may_ask(begin, j_.budget_)
                       ? by_facts
                       : names_->by_syntax(subject, begin, end);
        });
        if (!told) {
            out_.left.push_back(symbol);
            return;
        }
        if (const auto list = list_of(symbol, *told); list != nullptr) {
            use = use ? use : lines_.use(out_.file, begin, name.size());
            out_.found.push_back({symbol, list, *use});
            if (list == &NameUses::unexplained ||
                (j_.scan_.strings_count && list == &NameUses::quoted)) {
                if (++counted_[symbol] == j_.scan_.limit) {
                    j_.ends(symbol, out_.file);
                }
            }
        }
    }

    /// Where `told` belongs; null for what no answer tells of.
    std::vector<NameUse> NameUses::*list_of(std::size_t symbol, NameVerdict told) const {
        switch (told) {
        case NameVerdict::open:
            return &NameUses::unexplained;
        case NameVerdict::quoted:
            return &NameUses::quoted;
        case NameVerdict::along:
            return j_.symbols_.first[symbol] ? &NameUses::along : nullptr;
        case NameVerdict::again:
            return j_.scan_.again ? &NameUses::again : nullptr;
        case NameVerdict::taken:
            return &NameUses::taken;
        case NameVerdict::known:
        case NameVerdict::explained:
            return nullptr;
        }
        return nullptr;
    }

    const FileJudge& j_;
    std::string_view text_;
    Lines lines_;
    JudgedFile& out_;
    bool own_;               // a file of the languages asked about
    std::string_view words_; // of its code, where they are those of this text
    analysis::FlatMap<const AskedName*, bool> prose_;
    std::optional<FileNames> names_;
    analysis::FlatMap<std::size_t, std::size_t> counted_; // by symbol: those of FileJudge::counted
};

FileJudge::FileJudge(const IndexSnapshot& snap, const NameScan& scan, const Pass& pass,
                     const JudgedSymbols& symbols, const std::deque<AskedName>& asked,
                     WorkspaceWords& workspace, ParseBudget& budget, ScanTime& time)
    : snap_(snap), scan_(scan), pass_(pass), symbols_(symbols), asked_(asked),
      written_(spelled(asked)), workspace_(workspace), budget_(budget), time_(time),
      ended_(symbols.subjects.size()) {}

void FileJudge::ends(std::size_t symbol, std::uint32_t file) const {
    auto& first = ended_[symbol];
    auto known = first.load(std::memory_order_relaxed);
    while ((known == 0 || file + 1 < known) &&
           !first.compare_exchange_weak(known, file + 1, std::memory_order_relaxed)) {
    }
}

JudgedFile FileJudge::judge(std::uint32_t file, const ResumedScan& resumed, bool anew) const {
    JudgedFile out;
    out.file = file;
    if (time_.over()) {
        out.late = true;
        return out;
    }
    const FileText held(scan_, snap_.files()[file]->path);
    if (!held.present()) {
        return out; // it names nothing any more
    }
    const std::string_view text = held.view();
    if (resumed.goes_on()) {
        out.content = core::hash128(text);
        out.kept = anew ? std::nullopt : resumed.kept(file, out.content);
        if (out.kept) {
            return out;
        }
    }
    const analysis::parse::TimeLimit limit(kNamesTime);
    Reading reading(*this, text, out);
    const bool read = written_.in(
        text, [&](std::size_t name, std::uint32_t begin) { reading.place(asked_[name], begin); });
    out.late = !read || time_.was_over();
    out.whole = !out.late && !analysis::parse::TimeLimit::reached();
    return out;
}

} // namespace ulsp::indexer
