// The function that a line of a stack trace says it is in. Its number is of the text that ran, and
// after an edit another function may be at that line: the name still says which was meant.
#ifndef ULSP_ENGINE_SRC_INDEX_TRACE_FUNCTION_HPP
#define ULSP_ENGINE_SRC_INDEX_TRACE_FUNCTION_HPP

#include <string>
#include <string_view>

namespace ulsp::indexer::trace_detail {

struct FrameFunction {
    std::string name;     // TraceFrame::function
    std::string compiled; // TraceFrame::compiled
    std::string holder;   // TraceFrame::holder
};

/// The last part of the name, as code spells it: `open` of `at Desk.open (src/till.ts:8:3)`. ""
/// where the trace says none, or what no definition is called: `<module>`, a lambda, a constructor
/// of Java's. `path`: the frame's. `before`: the line above `line`, where Go and Rust have the
/// name.
FrameFunction function_of(std::string_view line, std::string_view before, std::string_view path);

} // namespace ulsp::indexer::trace_detail

#endif // ULSP_ENGINE_SRC_INDEX_TRACE_FUNCTION_HPP
