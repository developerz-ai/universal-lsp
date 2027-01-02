#include "index/file_judge.hpp"

#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/name_checked.hpp"
#include "index/name_given.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <set>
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
          own_(speech(judge.snap_.files()[out.file]->language()) == judge.pass_.group) {}

    /// The place at `begin` writes `name`.
    void place(const AskedName& name, std::uint32_t begin) {
        if (name.symbols().empty() || j_.time_.over() ||
            (j_.scan_.settled && j_.scan_.settled(out_.file, begin))) {
            return;
        }
        FileNames& names =
            names_ ? *names_ // read only when a word is found
                   : names_.emplace(j_.snap_, out_.file, text_, j_.workspace_, j_.scan_);
        const auto proven = own_ ? names.in_time(std::optional<ProvenPlace>{},
                                                 [&] { return names.proven(name, begin); })
                                 : std::nullopt;
        // One that is given to an object from outside may be anybody's, for who writes.
        const bool given =
            proven && proven->definition && j_.scan_.again && GivenMethods(names).written(begin);
        auto few = proven && !given ? name.concerned(*proven) : std::nullopt;
        // Whoever this file is done with stays so. Else each of the thousand places of a name would
        // be held against all of its thousand symbols, where none of them is proven.
        std::vector<std::size_t>& open = few ? *few : open_of(name);
        std::erase_if(open, [&](std::size_t symbol) { return done_with(symbol); });
        if (out_.found.capacity() - out_.found.size() < open.size()) {
            out_.found.reserve(
                std::max(out_.found.size() + open.size(), out_.found.capacity() * 2));
        }
        std::optional<NameUse> use; // the same for each of them
        told_.clear();
        for (const auto symbol : open) {
            judge(names, symbol, name.text(), begin, proven.has_value(), use);
        }
    }

private:
    /// The symbols that write themselves `name`, without those that place() saw this is done with.
    std::vector<std::size_t>& open_of(const AskedName& name) {
        const auto [known, fresh] = open_.try_emplace(&name);
        if (fresh) {
            known->second.assign(name.symbols().begin(), name.symbols().end());
        }
        return known->second;
    }

    /// Whether `list` has the place that is judged, for a symbol before this one.
    bool is_told(std::vector<NameUse> NameUses::*list) const {
        return std::ranges::find(told_, list) != told_.end();
    }

    bool done_with(std::size_t symbol) const {
        if (j_.symbols_.uses[symbol].more || j_.ended_before(symbol, out_.file)) {
            return true;
        }
        const auto here = counted_.find(symbol);
        return here != counted_.end() &&
               here->second + counted(j_.scan_, j_.symbols_.uses[symbol]) == j_.scan_.limit;
    }

    /// `proven`: an edge says what the place means.
    void judge(FileNames& names, std::size_t symbol, std::string_view name, std::uint32_t begin,
               bool proven, std::optional<NameUse>& use) {
        const auto& asked = j_.symbols_.subjects[symbol];
        if (!asked) {
            return; // no AskedName has one without a subject
        }
        const NameSubject& subject = *asked;
        const bool attribute = name == subject.attribute;
        const bool run = !attribute && name != subject.name; // one of run_words()
        if (run && (!own_ || (proven && subject.member))) {
            return; // the class has a method of that name itself
        }
        if (names.unread() ? attribute : names.is_attribute(subject, begin) != attribute) {
            return; // its other name is found there too
        }
        const auto end = begin + static_cast<std::uint32_t>(name.size());
        auto told = names.in_time(std::optional(NameVerdict::open), [&] {
            if (run) {
                return names.by_run(subject, begin, j_.budget_);
            }
            // Told beside a use too, which writes the name that this gives and not the module's.
            if (j_.scan_.imports_told && names.by_directive(subject, end) == NameVerdict::taken) {
                return std::optional(NameVerdict::taken);
            }
            auto by_facts = names.by_facts(subject, begin);
            if (!by_facts && j_.scan_.imports_told && names.told_by_a_use(subject, begin, end)) {
                by_facts = NameVerdict::known;
            }
            return by_facts || !names.may_ask(begin, j_.budget_)
                       ? by_facts
                       : names.by_syntax(subject, begin, end);
        });
        if (!told) {
            out_.left.push_back(symbol);
            return;
        }
        // An answer lists what no edge explains; whoever writes has what the modules say of it.
        if (j_.scan_.again && (*told == NameVerdict::open || *told == NameVerdict::explained)) {
            const auto ours = names.in_time(std::optional<bool>{}, [&] {
                return run || attribute ? std::nullopt : names.by_module_path(subject, begin);
            });
            told = !ours ? told : *ours ? NameVerdict::taken : NameVerdict::explained;
        }
        if (j_.scan_.again && *told == NameVerdict::presumed &&
            may_be_after_all(names, symbol, subject, begin)) {
            told = NameVerdict::open;
        }
        const bool others = *told == NameVerdict::explained || *told == NameVerdict::presumed;
        if (j_.scan_.again && others && !run && !attribute &&
            names.in_time(true, [&] { return GivenMethods(names).may_be(subject, begin); })) {
            told = NameVerdict::open;
        }
        if (const auto list = list_of(symbol, *told);
            list != nullptr && !(j_.scan_.as_one && is_told(list))) {
            told_.push_back(list);
            if (!use) {
                use = lines_.use(out_.file, begin, name.size());
            }
            out_.found.push_back({symbol, list, *use});
            if (list == &NameUses::unexplained ||
                (j_.scan_.strings_count && list == &NameUses::quoted)) {
                if (++counted_[symbol] == j_.scan_.limit) {
                    j_.ends(symbol, out_.file);
                }
            }
        }
    }

    /// Whether what stands around a place that is presumed to be another's says that the value may
    /// have the subject: the function names its type, or the file hands on the module that has it.
    bool may_be_after_all(const FileNames& names, std::size_t symbol, const NameSubject& subject,
                          std::uint32_t begin) {
        const auto* facts = facts_of_text();
        if (facts == nullptr) {
            return true; // nobody knows where its functions are
        }
        const auto size = static_cast<std::uint32_t>(text_.size());
        const auto around = subject.member ? function_around(*facts, begin, size)
                                           : analysis::extract::Span{0, size};
        const auto [known, fresh] = asks_.try_emplace({symbol, around.begin}, false);
        if (fresh) {
            known->second =
                subject.member
                    ? names_its_type(
                          j_.snap_, text_.substr(around.begin, around.end - around.begin),
                          [&](std::string_view type) { return names.related(type, subject); })
                    : std::ranges::any_of(subject.files, [&](std::uint32_t file) {
                          return j_.workspace_.handed_on_by(out_.file, *facts, text_, file);
                      });
        }
        return known->second;
    }

    /// What was extracted of the text that is judged: when it was indexed, or by the editor that
    /// shows it. Null: of neither.
    const analysis::extract::FileFacts* facts_of_text() {
        if (!facts_) {
            const auto& record = *j_.snap_.files()[out_.file];
            const auto content = core::hash128(text_);
            if (content == record.content) {
                facts_ = &record.extracted->surface();
            } else {
                shown_ =
                    j_.scan_.buffer_facts ? j_.scan_.buffer_facts(record.path, content) : nullptr;
                facts_ = shown_.get();
            }
        }
        return *facts_;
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
        case NameVerdict::presumed:
            return j_.scan_.again ? &NameUses::presumed : nullptr;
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
    bool own_; // a file of the languages asked about
    std::optional<FileNames> names_;
    analysis::FlatMap<std::size_t, std::size_t> counted_; // by symbol: those of FileJudge::counted
    analysis::FlatMap<const AskedName*, std::vector<std::size_t>> open_;
    std::vector<std::vector<NameUse> NameUses::*> told_;        // the lists that have the place
    std::shared_ptr<const analysis::extract::FileFacts> shown_; // what holds those of a buffer
    std::optional<const analysis::extract::FileFacts*> facts_;  // facts_of_text(), once asked
    /// may_be_after_all(), by symbol and by where the function begins.
    std::map<std::pair<std::size_t, std::uint32_t>, bool> asks_;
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

std::optional<std::vector<std::size_t>> FileJudge::writers(std::string_view text) const {
    const analysis::parse::TimeLimit limit(kNamesTime);
    std::vector<bool> written(asked_.size());
    if (!written_.in(text, [&](std::size_t name, std::uint32_t) { written[name] = true; })) {
        return std::nullopt;
    }
    std::set<std::size_t> out;
    for (std::size_t name = 0; name < asked_.size(); ++name) {
        if (written[name]) {
            const auto symbols = asked_[name].symbols();
            out.insert(symbols.begin(), symbols.end());
        }
    }
    return std::vector<std::size_t>(out.begin(), out.end());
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
    const auto& record = *snap_.files()[file];
    if (!pass_.abroad && record.extracted->summary().unparsed &&
        record.extracted->failure.empty() && core::hash128(text) == record.content) {
        auto symbols = writers(text);
        out.late = !symbols;
        out.passed = std::move(symbols).value_or(std::vector<std::size_t>{});
        return out;
    }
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
