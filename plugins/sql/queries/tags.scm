; Authored here: DerekStride/tree-sitter-sql ships no tags.scm.
; A table, view or type is a class and a column is a field; a function or
; procedure is a function. A table named in FROM / JOIN / REFERENCES is read,
; one named by INSERT or UPDATE is written. Indexes define no name here: no
; kind fits them.
(create_table
  (object_reference name: (identifier) @name)) @definition.class

(create_view
  (object_reference name: (identifier) @name)) @definition.class

(create_materialized_view
  (object_reference name: (identifier) @name)) @definition.class

(create_type
  (object_reference name: (identifier) @name)) @definition.type

(column_definition
  name: (identifier) @name) @definition.field

(create_function
  (object_reference name: (identifier) @name)) @definition.function

(create_procedure
  (object_reference name: (identifier) @name)) @definition.function

(relation
  (object_reference name: (identifier) @name)) @reference.read

(from
  (object_reference name: (identifier) @name)) @reference.read

(column_definition
  (object_reference name: (identifier) @name)) @reference.read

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
