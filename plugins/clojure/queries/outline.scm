; Document outline for Clojure (Zed capture names: @item, @name, @context).
(source
  (list_lit
    .
    value: (sym_lit name: (sym_name) @context)
    .
    value: (sym_lit name: (sym_name) @name)
    (#any-of? @context "ns" "def" "defonce" "defn" "defn-" "defmacro" "defmulti" "defmethod" "defrecord" "deftype" "defprotocol" "definterface" "deftest")) @item)
