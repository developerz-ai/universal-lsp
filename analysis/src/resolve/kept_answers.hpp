// The answers of a walk that may lead back to where it came from, each worked out once and kept
// for whoever asks next: the walk along Rust's `use`s (rust_taken.cpp). What was asked in the
// middle of a circle had half an answer, and is asked again once the circle is closed: so an answer
// never says who asked first.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KEPT_ANSWERS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KEPT_ANSWERS_HPP

#include <algorithm>
#include <cstddef>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

template <class Question, class Answer>
class KeptAnswers {
public:
    /// What `work` says to `question`; an empty answer while that one is still open.
    template <class Work>
    Answer once(Question question, const Work& work) {
        const auto [known, fresh] = known_.try_emplace(std::move(question));
        if (!fresh) {
            wants_ = std::min(wants_, known->second.wants);
            return known->second.answer;
        }
        const auto level = ++open_;
        const auto before = std::exchange(wants_, none);
        const auto first = passing_.size();
        passing_.push_back(known);
        known->second.wants = level;
        Answer out = work();
        --open_;
        const bool whole = wants_ >= level;
        known->second = {.answer = out, .wants = whole ? none : wants_};
        for (auto each = first + 1; each < passing_.size(); ++each) {
            if (whole) {
                known_.erase(passing_[each]); // it had none of this one, which has its answer now
            } else {
                passing_[each]->second.wants = std::min(passing_[each]->second.wants, wants_);
            }
        }
        if (whole) {
            passing_.resize(first);
        } else if (open_ == 0) { // the walk was cut
            for (const auto& each : passing_) {
                known_.erase(each);
            }
            passing_.clear();
        }
        wants_ = whole ? before : std::min(before, wants_);
        return out;
    }

    /// The walk goes no further: what every open question gets of it is not kept.
    void cut() noexcept { wants_ = 0; }

    std::size_t size() const noexcept { return known_.size(); }

private:
    static constexpr std::size_t none = std::numeric_limits<std::size_t>::max();

    struct Known {
        Answer answer;
        /// The outermost open question that it had no answer of, counted from 1; `none`: of none.
        std::size_t wants = none;
    };

    using Answers = std::map<Question, Known>;

    Answers known_;
    std::size_t open_ = 0;                            // how many questions are
    std::size_t wants_ = none;                        // of what is being worked out
    std::vector<typename Answers::iterator> passing_; // the open ones, and those that want one
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KEPT_ANSWERS_HPP
