// What an answer that reads the text of files may spend on parsing them.
#ifndef ULSP_ENGINE_SRC_INDEX_PARSE_BUDGET_HPP
#define ULSP_ENGINE_SRC_INDEX_PARSE_BUDGET_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace ulsp::indexer {

/// The processor time an answer gives the names of one file (parse::TimeLimit), which is
/// parsed again for them. An ordinary file takes milliseconds.
inline constexpr std::chrono::milliseconds kNamesTime = std::chrono::seconds{2};

/// The bytes of a file over the size limit that are searched for names. One of more is told unlooked
/// at.
inline constexpr std::uint64_t kMostSearched = std::uint64_t{64} << 20;

/// What is left of NameScan::most_parsed.
class ParseBudget {
public:
    explicit ParseBudget(std::size_t bytes) : left_(bytes) {}

    /// Whether `bytes` more may be parsed, and takes them.
    bool take(std::size_t bytes) {
        if (bytes > left_) {
            return false;
        }
        if (!endless()) { // several threads take from that one: not even the same number is written
            left_ -= bytes;
        }
        return true;
    }

    /// There is no limit: any number of threads may take from it.
    bool endless() const noexcept { return left_ == std::numeric_limits<std::size_t>::max(); }

private:
    std::size_t left_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_PARSE_BUDGET_HPP
