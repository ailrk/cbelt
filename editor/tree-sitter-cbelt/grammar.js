/// <reference types="tree-sitter-cli/dsl" />
// cbelt's signatures: docs/rules.md, "Signatures" and "Kinds, types and fields".
//
// A line ends a declaration unless the next goes on with it; src/scanner.c
// decides that. In a C file each `//@` comment is parsed by itself, so a line
// that goes on with the one before must stand alone, too: continuation.

// words with a meaning somewhere, which are names all the same before a `:`
const WORDS = ['type', 'heap', 'newtype', 'none', 'kind', 'unsafe', 'where', 'ptr', 'const', 'option', 'own', 'clears', 'locks', 'unlocks', 'locked', 'under', 'by', 'struct', 'enum'];

const named = ($, as) => [
  as.name === 'identifier' ? as : alias($.identifier, as),
  ...WORDS.map(w => alias(w, as)),
];

module.exports = grammar({
  name: 'cbelt',

  externals: $ => [$._end, $._open_end, $._blank_line, $._goes_on, $._error],
  extras: $ => [/\s/, $.comment, $._goes_on],
  word: $ => $.identifier,

  rules: {
    // a bare newline is something of its own so that after a broken line the
    // parser can begin again with the next
    source_file: $ => repeat(choice(seq($._item, $._end), $._blank_line)),

    _item: $ => choice(
      $.signature,
      $.field_declaration,
      $.type_declaration,
      $.newtype_declaration,
      $.kind_declaration,
      $.continuation,
    ),

    signature: $ => seq(
      optional('unsafe'),
      field('name', $._name),
      ':',
      field('type', $._arrows),
      optional($.where_clause),
    ),

    field_declaration: $ => seq(
      field('struct', choice($.identifier, $.tagged_name)),
      '.',
      field('field', choice(...named($, $.field_identifier))),
      ':',
      field('type', $._arrows),
      optional(seq('by', field('index', $._type))),
      optional(seq('under', field('lock', $.identifier))),
    ),

    type_declaration: $ => seq(
      optional('heap'),
      'type',
      field('name', choice($.identifier, $.tagged_name)),
      repeat($.parameter),
      optional($.where_clause),
    ),

    newtype_declaration: $ => seq(
      'newtype',
      field('name', $.identifier),
      repeat($.parameter),
      '=',
      field('type', alias($.identifier, $.type_identifier)),
      repeat(seq('|', field('type', alias($.identifier, $.type_identifier)))),
      optional(seq('none', field('none', $.number))),
    ),

    parameter: $ => seq('(', optional(choice('+', '?')), field('name', $.type_variable), ':', field('kind', $.identifier), ')'),

    kind_declaration: $ => seq(
      'kind',
      field('name', $.identifier),
      '=',
      field('brand', $.identifier),
      repeat(seq('|', field('brand', $.identifier))),
    ),

    continuation: $ => choice(
      seq('->', $._arrows, optional($.where_clause)),
      seq($._arrows, optional($.where_clause)),
      $.where_clause,
    ),

    _arrows: $ => choice($._type, $.function_type),

    // the last is the result; _open_end: the text ends in an arrow, as a `//@` line may
    function_type: $ => seq(
      repeat1(prec.left(seq(field('parameter', choice($._type, $.variadic)), '->'))),
      choice(field('result', $._type), $._open_end),
    ),

    variadic: _ => '...',

    _type: $ => choice(
      alias($.identifier, $.type_identifier),
      $.tagged_name,
      $.type_variable,
      $.parenthesized_type,
      $.pointer_type,
      $.const_type,
      $.option_type,
      $.applied_type,
      $.owned_type,
    ),

    // own ArenaTemp 'r, locks u32 ptr: the word is of all that follows
    owned_type: $ => prec(-1, seq(choice('own', 'clears', 'locks', 'unlocks', 'locked'), $._type)),
    tagged_name: $ => seq(choice('struct', 'enum'), field('name', $.identifier)),
    parenthesized_type: $ => seq('(', $._arrows, ')'),
    pointer_type: $ => seq($._type, 'ptr'),
    const_type: $ => seq($._type, 'const'),
    option_type: $ => seq($._type, 'option'),
    applied_type: $ => seq($._type, field('argument', choice($.type_variable, $.parameter, alias($.identifier, $.brand)))),

    // not looked at by cbelt yet: words and signs, as written
    where_clause: $ => seq(
      'where',
      repeat1(choice($.type_variable, $.identifier, $.number, $.operator, '(', ')', ',')),
    ),
    operator: _ => token(choice('!=', '==', '<=', '>=', '=', '<', '>', '&&', '||', '!', '+', '-', '*')),
    number: _ => /-?[0-9][0-9a-zA-Z]*/,

    _name: $ => choice(...named($, $.identifier)),

    identifier: _ => /[A-Za-z_][A-Za-z0-9_]*/,
    type_variable: _ => /'[A-Za-z0-9_]+/,
    comment: _ => token(seq('//', /[^\n]*/)),
  },
});
