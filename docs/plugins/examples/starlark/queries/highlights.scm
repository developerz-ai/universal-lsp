; Authored here: Starlark colours over the Python grammar. On one node the last
; pattern wins, so the generic ones come first.

(identifier) @variable
(keyword_argument name: (identifier) @property)
(function_definition name: (identifier) @function)
(call function: (identifier) @function)
((call function: (identifier) @keyword) (#eq? @keyword "load"))

(comment) @comment
(string) @string
[(integer) (float)] @number
[(true) (false) (none)] @constant.builtin

["def" "return" "if" "elif" "else" "for" "in" "not" "and" "or" "pass" "lambda"] @keyword
