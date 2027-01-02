; Authored here: DerekStride/tree-sitter-sql ships no tags.scm.
; A table or a view is a struct and a column is a field; a function or
; procedure is a function. A table named in FROM / JOIN / REFERENCES is read,
; one named by INSERT or UPDATE is written. Indexes define no name here: no
; kind fits them.
(create_table
  (object_reference name: (identifier) @name)) @definition.struct

(create_view
  (object_reference name: (identifier) @name)) @definition.struct

(create_materialized_view
  (object_reference name: (identifier) @name)) @definition.struct

(create_type
  (object_reference name: (identifier) @name)) @definition.type

(column_definition
  name: (identifier) @name) @definition.field

; The name stands before the arguments: what it RETURNS may be a type or a table of its own.
(create_function
  (object_reference name: (identifier) @name)
  (function_arguments)) @definition.function

(create_procedure
  (object_reference name: (identifier) @name)) @definition.function

(relation
  (object_reference name: (identifier) @name)) @reference.read

(from
  (object_reference name: (identifier) @name)) @reference.read

(column_definition
  (object_reference name: (identifier) @name)) @reference.read
(constraint
  (object_reference name: (identifier) @name)) @reference.read
; A type of one's own, or a table's row: an argument, what a function gives, 'open'::status.
(function_argument custom_type: (object_reference name: (identifier) @name)) @reference.read
(create_function custom_type: (object_reference name: (identifier) @name)) @reference.read
(cast custom_type: (object_reference name: (identifier) @name)) @reference.read
(alter_column (object_reference name: (identifier) @name)) @reference.read

; CREATE TRIGGER t AFTER INSERT ON orders EXECUTE FUNCTION count_orders().
(create_trigger
  (keyword_on) . (object_reference name: (identifier) @name)) @reference.read
(create_trigger
  [(keyword_function) (keyword_procedure)]
  . (object_reference name: (identifier) @name)) @reference.call

(create_index
  (object_reference name: (identifier) @name)) @reference.read

(alter_table
  (object_reference name: (identifier) @name)) @reference.write

(insert
  (object_reference name: (identifier) @name)) @reference.write

(update
  (relation
    (object_reference name: (identifier) @name))) @reference.write

(invocation
  (object_reference name: (identifier) @name)) @reference.call
