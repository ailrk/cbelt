/* How what was found is shown (tell.h). */
#define _GNU_SOURCE /* isatty */
#include "tell.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "prints, and sorts with qsort"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define C_RESET "\x1b[0m"
#define C_BOLD  "\x1b[1m"
#define C_DIM   "\x1b[2m"
#define C_RED   "\x1b[1;31m"
#define C_GREEN "\x1b[1;32m"
#define C_BLUE  "\x1b[1;34m"

TellStyle Tell_DefaultStyle(void) {
    char const *no_color = getenv("NO_COLOR");
    b32 wants_none = no_color && no_color[0];
    return isatty(STDOUT_FILENO) && !wants_none ? Tell_Pretty : Tell_Plain;
}

internal int finding_cmp(void const *a, void const *b) {
    Finding const *x = *(Finding *const *)a;
    Finding const *y = *(Finding *const *)b;
    i32 by_file = Str8Cmp(x->file, y->file);
    if (by_file)
        return by_file;
    if (x->line != y->line)
        return x->line < y->line ? -1 : 1;
    return (x->col > y->col) - (x->col < y->col);
}

/* the types in a message in their colours, or as they are */
internal void print_what(String8 what, TellStyle style) {
    for (usize i = 0; i < what.size; i++) {
        u8 c = what.str[i];
        b32 is_mark = c == MARK_WANT[0] || c == MARK_HAVE[0] || c == MARK_END[0];
        if (!is_mark)
            putchar(c);
        else if (style == Tell_Pretty)
            fputs(c == MARK_WANT[0] ? C_GREEN : c == MARK_HAVE[0] ? C_RED : C_RESET C_BOLD, stdout);
    }
}

internal String8 source_line(Arena *arena, Finding *f) {
    b32 there = b_false;
    String8 rest = read_file(arena, f->file, &there);
    String8 line = { 0 };
    for (u32 i = 0; i < f->line; i++)
        line = Str8Eat(&rest, '\n');
    return line;
}

/* how much of the line it is about: the word that begins there */
internal usize word_length(String8 line, usize from) {
    usize end = from;
    while (end < line.size) {
        u8 c = line.str[end];
        b32 in_word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!in_word)
            break;
        end++;
    }
    return Max(end - from, (usize)1);
}

internal void print_spaces(usize count) {
    for (usize i = 0; i < count; i++)
        putchar(' ');
}

internal void tell_pretty(Finding *f) {
    printf(C_RED "error" C_RESET C_DIM "[%.*s]" C_RESET C_BOLD " ", Str8Expand(f->rule));
    print_what(f->what, Tell_Pretty);
    printf(C_RESET "\n");

    ArenaTemp t = ScratchGet(0, 0);
    String8 line = source_line(t.arena, f);
    String8 number = Str8F(t.arena, "%u", f->line);
    usize margin = number.size + 1;
    print_spaces(number.size);
    printf(C_BLUE "-->" C_RESET " %.*s:%u:%u\n", Str8Expand(f->file), f->line, f->col);

    /* the line without its indent, a tab as one space: the mark must stand under its word */
    usize indent = 0;
    while (indent < line.size && (line.str[indent] == ' ' || line.str[indent] == '\t'))
        indent++;
    printf(C_BLUE "%.*s |" C_RESET " ", Str8Expand(number));
    for (usize i = indent; i < line.size; i++)
        putchar(line.str[i] == '\t' ? ' ' : line.str[i]);
    putchar('\n');

    usize at = f->col ? f->col - 1 : 0;
    at = Max(at, indent);
    print_spaces(margin);
    printf(C_BLUE "|" C_RESET " ");
    print_spaces(at - indent);
    fputs(C_RED, stdout);
    usize length = word_length(line, at);
    for (usize i = 0; i < length; i++)
        putchar('^');
    printf(C_RESET "\n\n");
    ScratchRelease(t);
}

internal void tell_plain(Finding *f) {
    printf("%.*s:%u:%u: error: ", Str8Expand(f->file), f->line, f->col);
    print_what(f->what, Tell_Plain);
    printf(" [%.*s]\n", Str8Expand(f->rule));
}

/* brand 3, kind 1: the rules in the order they are first met */
internal void print_rules(Finding **sorted, u32 count) {
    char const *before = "";
    for (u32 i = 0; i < count; i++) {
        u32 same = 0, earlier = 0;
        for (u32 k = 0; k < count; k++) {
            b32 is_same = Str8Match(sorted[k]->rule, sorted[i]->rule);
            same += is_same;
            earlier += is_same && k < i;
        }
        if (earlier)
            continue;
        printf("%s%.*s %u", before, Str8Expand(sorted[i]->rule), same);
        before = ", ";
    }
}

void Tell_All(Lint *l, TellStyle style) {
    ArenaTemp t = ScratchGet(&l->all, 1);
    Finding **sorted = PushArray(t.arena, Finding *, l->found + 1);
    u32 count = 0;
    for (Finding *f = l->findings; f; f = f->next)
        sorted[count++] = f;
    qsort(sorted, count, sizeof(Finding *), finding_cmp);
    for (u32 i = 0; i < count; i++) {
        if (style == Tell_Pretty)
            tell_pretty(sorted[i]);
        else
            tell_plain(sorted[i]);
    }

    if (style == Tell_Plain) {
        printf("cbelt: %u found; unsafe: %u lines in %u places\n", l->found, l->unsafe_lines, l->unsafe_ranges);
    } else {
        if (count) {
            printf(C_RED "✗ %u found" C_RESET C_DIM " (", count);
            print_rules(sorted, count);
            printf(")" C_RESET);
        } else {
            printf(C_GREEN "✓ nothing found" C_RESET);
        }
        printf(C_DIM "   unsafe: %u lines in %u places" C_RESET "\n", l->unsafe_lines, l->unsafe_ranges);
    }
    ScratchRelease(t);
}
