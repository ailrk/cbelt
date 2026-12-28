#include "tree_sitter/parser.h"

/* What a newline is, by cbelt's rule and not by what the parser hopes for, so
 * that a broken line spoils only itself:
 *
 *   GOES_ON     the next line begins with `->` or `where`, or this one ends in
 *               `->` (there OPEN_END is possible): as if it were a space
 *   END         it ends a declaration
 *   BLANK_LINE  nothing was begun, or something broken was: begin again
 *
 * At the end of the text a declaration ends, too, and may end in `->`
 * (OPEN_END): each `//@` comment of a C file is a text of its own. */

enum { END, OPEN_END, BLANK_LINE, GOES_ON, ERROR };

void *tree_sitter_cbelt_external_scanner_create(void) {
    return 0;
}
void tree_sitter_cbelt_external_scanner_destroy(void *p) {
    (void)p;
}
unsigned tree_sitter_cbelt_external_scanner_serialize(void *p, char *buffer) {
    (void)p;
    (void)buffer;
    return 0;
}
void tree_sitter_cbelt_external_scanner_deserialize(void *p, char const *buffer, unsigned length) {
    (void)p;
    (void)buffer;
    (void)length;
}

static bool is_blank(int32_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool goes_on(TSLexer *lexer) {
    for (;;) {
        while (is_blank(lexer->lookahead))
            lexer->advance(lexer, false);
        if (lexer->lookahead != '/')
            break;
        /* a comment between the two lines changes nothing */
        lexer->advance(lexer, false);
        if (lexer->lookahead != '/')
            return false;
        while (lexer->lookahead != '\n' && !lexer->eof(lexer))
            lexer->advance(lexer, false);
    }
    if (lexer->lookahead == '-') {
        lexer->advance(lexer, false);
        return lexer->lookahead == '>';
    }
    for (char const *c = "where"; *c; c++) {
        if (lexer->lookahead != *c)
            return false;
        lexer->advance(lexer, false);
    }
    return is_blank(lexer->lookahead);
}

bool tree_sitter_cbelt_external_scanner_scan(void *p, TSLexer *lexer, bool const *valid) {
    (void)p;
    bool after_error = valid[ERROR];
    bool after_arrow = valid[OPEN_END] && !after_error;
    bool nothing_begun = valid[BLANK_LINE] && !after_error;

    while (is_blank(lexer->lookahead) && lexer->lookahead != '\n')
        lexer->advance(lexer, true);

    if (lexer->eof(lexer)) {
        lexer->result_symbol = after_arrow ? OPEN_END : END;
        return !after_error && (after_arrow || valid[END]);
    }
    if (lexer->lookahead != '\n')
        return false;
    lexer->advance(lexer, false);
    lexer->mark_end(lexer);

    if (nothing_begun)
        lexer->result_symbol = BLANK_LINE;
    else if (after_arrow || goes_on(lexer))
        lexer->result_symbol = GOES_ON;
    else
        lexer->result_symbol = valid[END] && !after_error ? END : BLANK_LINE;
    return true;
}
