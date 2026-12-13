; From tree-sitter-grammars/tree-sitter-svelte (MIT, grammar-svelte in third_party/manifest.json): queries/highlights.scm.
; Copyright (c) 2024 Amaan Qureshi <amaanq12@gmail.com>
; SPDX-License-Identifier: MIT
; Copied so the plugin is self-contained; keep in step with the vendored grammar pin.

; inherits: html

(raw_text) @none

[
  "as"
  "key"
  "html"
  "snippet"
  "render"
] @keyword

"const" @type.qualifier

[
  "if"
  "else"
  "then"
] @keyword.conditional

"each" @keyword.repeat

[
  "await"
  "then"
] @keyword.coroutine

"catch" @keyword.exception

"debug" @keyword.debug

[
  "{"
  "}"
] @punctuation.bracket

[
  "#"
  ":"
  "/"
  "@"
] @tag.delimiter
