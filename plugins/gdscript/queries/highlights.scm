; Authored here: PrestonKnopp/tree-sitter-gdscript ships no queries.

(comment) @comment
(string) @string
(string_name) @string.special
(node_path) @string.special
(get_node) @string.special
(escape_sequence) @string.escape
(integer) @number
(float) @number
[(true) (false) (null)] @constant.builtin

[
  "and" "as" "await" "break" "class" "class_name" "const" "continue" "elif"
  "else" "enum" "extends" "for" "func" "if" "in" "is" "match" "not" "or"
  "pass" "return" "signal" "var" "when" "while"
] @keyword
(static_keyword) @keyword
(breakpoint_statement) @keyword

(annotation "@" @attribute (identifier) @attribute)

(class_name_statement name: (name) @type)
(class_definition name: (name) @type)
(enum_definition name: (name) @type)
(type (identifier) @type)

(function_definition name: (name) @function)
(constructor_definition "_init" @constructor)
(call . (identifier) @function)
(attribute_call . (identifier) @function.method)

(signal_statement name: (name) @property)
(const_statement name: (name) @constant)
(enumerator left: (identifier) @constant)
(variable_statement name: (name) @variable)
(parameters (identifier) @variable.parameter)
(typed_parameter . (identifier) @variable.parameter)
(default_parameter . (identifier) @variable.parameter)
(typed_default_parameter . (identifier) @variable.parameter)

[
  "+" "-" "*" "/" "%" "**" "=" ":=" "==" "!=" "<" "<=" ">" ">=" "+=" "-=" "*="
  "/=" "%=" "&&" "||" "!" "&" "|" "^" "~" "<<" ">>" "->"
] @operator

["(" ")" "[" "]" "{" "}"] @punctuation.bracket
["," "." ":"] @punctuation.delimiter
