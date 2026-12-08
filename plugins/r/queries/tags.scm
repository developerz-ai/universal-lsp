; From r-lib/tree-sitter-r (MIT, grammar-r in third_party/manifest.json): queries/tags.scm.
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.
; Adapted: top-level literal assignments added as variables; the quoted-name
; forms ("f" <- function) dropped, since the name would carry its quotes.

(binary_operator
    lhs: (identifier) @name
    operator: "<-"
    rhs: (function_definition)
) @definition.function

(binary_operator
    lhs: (identifier) @name
    operator: "="
    rhs: (function_definition)
) @definition.function

(program
    (binary_operator
        lhs: (identifier) @name
        operator: ["<-" "="]
        rhs: [(string) (float) (integer) (complex) (true) (false)]
    ) @definition.variable)

(call
    function: (identifier) @name
) @reference.call

(call
    function: (namespace_operator
        rhs: (identifier) @name
    )
) @reference.call
