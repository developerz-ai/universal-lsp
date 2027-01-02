// Python: which parameter `cls` is what its method is called on, wherever that reads it.
//
// It is the first one, whatever the method is: the class of a `@classmethod`, of `__new__`, of
// `__init_subclass__` and `__class_getitem__`, which Python makes one without a word, and of what
// another decorator (`@validator`, `@declared_attr`) or `make = classmethod(make)` makes one; the
// class that a metaclass has made, whose methods are the metaclass's; and the object where somebody
// calls their `self` so, whose attributes are its class's as well. Of 1,762 such methods in Django,
// Home Assistant and Spark 110 have no `@classmethod`, and `cls` is a class in each.
//
// It is none in a `@staticmethod`, by whatever name the file has for that, but `__new__`, for that
// is one anyway; where it takes all there is, `*cls`; and where the method gives the name to
// something else as well, `cls = other` or `for cls in all`, in a comprehension or a `lambda` too:
// which of them a use means is not looked at.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CALLED_ON_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CALLED_ON_HPP

#include "analysis/parse/locals.hpp"
#include "collector.hpp"

#include <span>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Sets RawParam::called_on of `params`, those of one tree, whose names are `locals`. What is
/// around the function is not looked at: outside a class it is called on nothing.
void find_called_on(std::span<RawParam> params, const parse::LocalsIndex& locals,
                    std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CALLED_ON_HPP
