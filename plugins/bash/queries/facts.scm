; Extraction facts for Bash, run after tags.scm (capture vocabulary:
; analysis/include/analysis/extract/rules.hpp).

; source lib/log.sh, . ./lib/log.sh, source "lib/log.sh": a literal path only.
; A computed one (source "$(dirname "$0")/x.sh", source "$DIR/x.sh") names no
; file that can be read off the text, and is left out.
(command
  name: (command_name (word) @_cmd (#any-of? @_cmd "source" "."))
  . argument: [
    (word) @import.source
    (raw_string) @import.source
    (string . (string_content) @import.source .)
  ]) @import

; Environment variables: `export NAME=value`, `export NAME`. A plain `$NAME`
; may be a shell variable, so reads are not mentions.
(declaration_command
  "export"
  (variable_assignment name: (variable_name) @literal.env_var))
(declaration_command
  "export"
  (variable_name) @literal.env_var)
