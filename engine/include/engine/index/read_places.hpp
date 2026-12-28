// What the syntax said of the places that scans for a name asked about (index/name_syntax.hpp),
// kept by what their files hold. A question asked again, by another tool or after a save
// elsewhere, is about the same places: without this each `explore` of a name parsed all of its
// files anew, and each `relations` after any save (56 and 68 % of their processor time on this
// repository). The trees themselves are not kept: they take 20 to 60 times their text, 47 MiB
// for one common name here (docs/engine/performance.md).
//
// An answer says what the text says, whatever the index knows, so it outlives a snapshot: every
// version of a workspace's index shares one ReadPlaces, and what a scan makes of an answer is
// worked out again for each. It goes with the last of them, when the workspace is unloaded.
#ifndef ULSP_ENGINE_INDEX_READ_PLACES_HPP
#define ULSP_ENGINE_INDEX_READ_PLACES_HPP

#include "engine/core/hash.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <tuple>

namespace ulsp::analysis::parse {
class Language;
class LanguageRegistry;
} // namespace ulsp::analysis::parse

namespace ulsp::indexer {

class SyntaxAnswers;
class SyntaxText;

/// Thread-safe. The languages must outlive it. Past `cap` bytes the answers about the texts
/// asked about least recently go; who still reads some keeps them.
class ReadPlaces {
public:
    /// Eleven common names take 0.9 MiB here, ten in a Rails repository 0.2 MiB.
    static constexpr std::size_t default_cap = std::size_t{4} << 20;
    /// The most that one text's take, as a share of the cap. With more places than that a text
    /// is parsed for each question, as if nothing were kept, and sends away nobody else's.
    static constexpr std::size_t one_text = 8;

    explicit ReadPlaces(std::size_t cap = default_cap) : cap_(cap) {}

    /// What was said of the text with the hash `content`, which `path` holds, read as
    /// `language`, and is added to there. Never null.
    std::shared_ptr<SyntaxAnswers> answers(std::string_view path,
                                           const analysis::parse::Language& language,
                                           const core::Hash128& content);

    /// The same where something was said of it, else null. Nobody can tell that this was asked.
    std::shared_ptr<const SyntaxAnswers> known(const analysis::parse::Language& language,
                                               const core::Hash128& content) const;

    /// `said`, of answers(), was given one more. What went since stays gone.
    void weigh(const analysis::parse::Language& language, const core::Hash128& content,
               const std::shared_ptr<SyntaxAnswers>& said);

    /// Lets go of every text that its file, by `indexed(path, content)`, does not hold now: a
    /// file saved all day has as many as saves. Of two files with one text the one that asked
    /// first counts: when that is changed, the other is parsed once more.
    void keep(const std::function<bool(std::string_view, const core::Hash128&)>& indexed);

    /// `text`, whose hash is `content`, parsed as `language`. While somebody holds a text it is
    /// the same for all: of several who ask at once one parses and the others wait for it. When
    /// that one is stopped the next one parses.
    std::shared_ptr<const SyntaxText> parse(const analysis::parse::Language& language,
                                            const analysis::parse::LanguageRegistry& languages,
                                            std::string_view text, const core::Hash128& content,
                                            const std::stop_token& stop);

    /// What the answers take.
    std::size_t bytes() const noexcept { return bytes_.load(); }

    /// The texts with answers.
    std::size_t size() const;

    /// How often a text was parsed so far.
    std::uint64_t parses() const noexcept { return parses_.load(); }

private:
    using Key = std::tuple<std::uint64_t, std::uint64_t, const analysis::parse::Language*>;

    struct Kept {
        Key key;
        std::string path;
        std::shared_ptr<SyntaxAnswers> said;
        std::size_t bytes = 0; // as counted in bytes_
    };

    /// One parse, those who wait for it, and those who came while it was read.
    struct Parse {
        bool done = false;
        std::weak_ptr<const SyntaxText> text; // expired: stopped, or nobody reads it now
        std::size_t waiting = 0;
        std::shared_ptr<const SyntaxText> handed; // to those, however soon the first is done
    };

    static Key key_of(const analysis::parse::Language& language, const core::Hash128& content) {
        return {content.low, content.high, &language};
    }

    /// Counts what `kept` takes now, and moves what is over the cap to `gone`. Under the lock.
    void count(Kept& kept, std::list<Kept>& gone);
    void drop(std::list<Kept>::iterator kept, std::list<Kept>& gone);
    void finish(Parse& parse, const std::shared_ptr<const SyntaxText>& text);

    std::size_t cap_;
    mutable std::mutex mutex_;
    std::list<Kept> kept_; // the most recently asked about first
    std::map<Key, std::list<Kept>::iterator> where_;
    std::atomic<std::size_t> bytes_{0};

    std::condition_variable_any parsed_;
    std::map<Key, std::shared_ptr<Parse>> parsing_;
    std::atomic<std::uint64_t> parses_{0};
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_READ_PLACES_HPP
