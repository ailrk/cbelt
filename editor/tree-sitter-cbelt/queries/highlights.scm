; later patterns win

(comment) @comment

(signature name: (identifier) @function)
(field_declaration struct: (identifier) @type)
(field_identifier) @variable.member

(type_declaration name: (identifier) @type.definition)
(newtype_declaration name: (identifier) @type.definition)
(kind_declaration name: (identifier) @type.definition)
(kind_declaration brand: (identifier) @constant)
(parameter kind: (identifier) @type)

(type_identifier) @type
(tagged_name name: (identifier) @type)
((type_identifier) @type.builtin
  (#any-of? @type.builtin
    "unit" "never" "u8" "u16" "u32" "u64" "i8" "i16" "i32" "i64" "f32" "f64" "usize" "isize" "b32" "char" "int"))

(type_variable) @variable.parameter
(brand) @constant
((brand) @constant.builtin (#any-of? @constant.builtin "any" "static"))
((parameter kind: (identifier) @type.builtin) (#eq? @type.builtin "region"))
(where_clause (identifier) @variable)

["type" "newtype" "kind" "struct" "enum"] @keyword.type
["unsafe" "heap" "own" "clears" "locks" "unlocks" "locked" "under" "by" "none"] @keyword.modifier
"where" @keyword
["ptr" "const" "option"] @type.qualifier

; a function or field may be called as one of those words
(signature name: (identifier) @function)
(field_declaration field: (field_identifier) @variable.member)

(variadic) @punctuation.special
(number) @number
["->" "=" "|" "+" "?"] @operator
(operator) @operator
["(" ")"] @punctuation.bracket
[":" "." ","] @punctuation.delimiter

(field_declaration lock: (identifier) @variable.member)
