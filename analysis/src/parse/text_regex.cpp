#include "analysis/parse/text_regex.hpp"

#include "engine/core/error.hpp"

#include <limits>
#include <locale>

namespace ulsp::analysis::parse {
namespace {

#ifdef __GLIBCXX__
constexpr auto kLoop = std::regex_constants::__polynomial;
#else
constexpr auto kLoop = std::regex_constants::optimize; // libc++ and MSVC know one way
#endif

// libstdc++'s ctype<char>::narrow caches each character's result on first use,
// a plain write into the shared facet; std::regex's scanner narrows every
// character it reads. Queries compile on whichever worker needs them first, so
// two compiles race on that cache (GCC PR 77704). Filling it once, before the
// first compile, leaves every later call a read.
void fill_narrow_cache() {
    static const bool filled = [] {
        // Keep the locale alive: use_facet's reference is owned by it, and the
        // temporary in use_facet(...) would leave it dangling under GCC 13.
        const std::locale loc;
        const auto& ctype = std::use_facet<std::ctype<char>>(loc);
        for (int c = 1; c <= std::numeric_limits<unsigned char>::max(); ++c) {
            (void)ctype.narrow(static_cast<char>(c), '\0');
        }
        return true;
    }();
    (void)filled;
}

std::regex compile(std::string_view pattern, std::regex::flag_type how) {
    fill_narrow_cache();
    return std::regex(pattern.begin(), pattern.end(), std::regex::ECMAScript | how);
}

bool looks_back(std::string_view pattern) {
    for (std::size_t i = 0; i + 1 < pattern.size(); ++i) {
        if (pattern[i] == '\\') {
            ++i;
            if (pattern[i] >= '1' && pattern[i] <= '9') {
                return true;
            }
        }
    }
    return false;
}

std::regex compile_short(std::string_view pattern, const std::string& what) {
    const auto quoted = what + ": regex '" + std::string(pattern) + "' ";
    if (looks_back(pattern)) {
        throw core::ConfigError("parse::CompiledQuery", quoted + "looks back at a group (\\1)",
                                "compare two captures with #eq?, or write the text out");
    }
    try {
        return compile(pattern, std::regex_constants::optimize);
    } catch (const std::regex_error& error) {
        throw core::ConfigError("parse::CompiledQuery",
                                quoted + "does not compile: " + error.what(),
                                "rewrite the predicate's regex in ECMAScript syntax");
    }
}

} // namespace

TextRegex::TextRegex(std::string_view pattern, const std::string& what)
    : pattern_(pattern), short_(compile_short(pattern, what)), long_(std::make_unique<Looping>()) {}

const std::regex& TextRegex::of(std::string_view text) const {
    if (text.size() <= kShort) {
        return short_;
    }
    long_->once.call([&] { long_->regex = compile(pattern_, kLoop); });
    return long_->regex;
}

} // namespace ulsp::analysis::parse
