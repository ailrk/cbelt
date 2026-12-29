/* What clang says of a file, in the terms the rest needs (source.h). */
#define _GNU_SOURCE /* realpath */
#include "source.h"
#include <cbelt.h>
#include "names.h"

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#include <stdio.h>
#include <stdlib.h>

String8 cx_string(Arena *arena, CXString s) {
    char const *c = clang_getCString(s);
    String8 r = c ? Str8Copy(arena, Str8C(c)) : Str8(0, 0);
    clang_disposeString(s);
    return r;
}

b32 has_substr(String8 s, String8 what) {
    return Str8FindSubstr(s, what) != STR8_NOT_FOUND;
}

/* ---- saying ---- */

b32 first_time(Arena *arena, Seen **seen, String8 text) {
    for (Seen *s = *seen; s; s = s->next)
        if (Str8Match(s->text, text))
            return b_false;
    Seen *s = PushStruct(arena, Seen);
    s->text = Str8Copy(arena, text);
    s->next = *seen;
    *seen = s;
    return b_true;
}

/* a header is met once per file that includes it, and told once */
void report_at(Lint *l, String8 file, u32 line, u32 col, char const *rule, String8 what) {
    ArenaTemp t = ScratchGet(&l->all, 1);
    String8 text = Str8F(t.arena, "%.*s:%u:%u:%s:%.*s", Str8Expand(file), line, col, rule, Str8Expand(what));
    b32 is_new = first_time(l->all, &l->seen, text);
    ScratchRelease(t);
    if (!is_new)
        return;
    Finding *f = PushStruct(l->all, Finding);
    f->file = Str8Copy(l->all, file);
    f->line = line;
    f->col = col;
    f->rule = Str8Copy(l->all, Str8C(rule));
    f->what = Str8Copy(l->all, what);
    f->next = l->findings;
    l->findings = f;
    l->found++;
}

/* ---- files ---- */

/* one name for one file, however it was reached: from here if it is under here */
String8 clean_path(Arena *arena, String8 path) {
    char *real = realpath(Str8CStr(arena, path), 0);
    char *here = realpath(".", 0);
    String8 r = path;
    if (real && here) {
        r = Str8Copy(arena, Str8C(real));
        String8 dir = Str8Cat2(arena, Str8C(here), Str8Lit("/"));
        if (Str8HasPrefix(r, dir))
            r = Str8Skip(r, dir.size);
    }
    free(real);
    free(here);
    return r;
}

SourceFile *file_of(Lint *l, CXFile file) {
    if (!file)
        return 0;
    for (SourceFile *f = l->files; f; f = f->next)
        if (clang_File_isEqual(f->file, file))
            return f;
    SourceFile *f = PushStruct(l->arena, SourceFile);
    f->file = file;
    f->name = clean_path(l->arena, cx_string(l->arena, clang_getFileName(file)));
    f->library = Str8Match(Str8PathBase(f->name), Str8Lit("cbelt.h"));
    f->next = l->files;
    l->files = f;
    return f;
}

/* where it lands: a macro's own text is where the macro is used, its arguments are where they stand */
Place place_of(Lint *l, CXSourceLocation loc) {
    CXFile file = 0;
    Place p = { 0 };
    clang_getFileLocation(loc, &file, &p.line, &p.col, 0);
    p.file = file_of(l, file);
    return p;
}

b32 spelled_in_library(Lint *l, CXSourceLocation loc) {
    CXFile file = 0;
    clang_getSpellingLocation(loc, &file, 0, 0, 0);
    SourceFile *f = file_of(l, file);
    return f && f->library;
}

/* a function Slice makes: written in cbelt.h, but landing elsewhere */
b32 made_by_library(Lint *l, CXCursor fn) {
    CXSourceLocation start = clang_getRangeStart(clang_getCursorExtent(fn));
    SourceFile *f = place_of(l, start).file;
    return f && !f->library && spelled_in_library(l, start);
}

b32 is_unsafe(SourceFile *f, u32 line) {
    for (UnsafeRange *r = f->unsafe; r; r = r->next)
        if (line >= r->line0 && line <= r->line1)
            return b_true;
    return b_false;
}

void report(Lint *l, CXCursor c, char const *rule, String8 what) {
    Place p = place_of(l, clang_getCursorLocation(c));
    report_at(l, p.file->name, p.line, p.col, rule, what);
}

/* ---- comments and unsafe ranges: read from the tokens ---- */

internal SigNode *add_sig(Lint *l, String8 file, u32 line, u32 col, String8 text) {
    SigNode *n = PushStruct(l->arena, SigNode);
    n->file = file;
    n->line = line;
    n->col = col;
    n->text = text;
    n->sig = Sig_Parse(l->arena, text);
    n->next = l->sigs;
    l->sigs = n;
    if (n->sig.error.size)
        report_at(l, file, line, col, "signature", n->sig.error);
    return n;
}

/* a line goes on with the one before it if either has the arrow between them */
internal b32 goes_on(String8 before, String8 text) {
    return before.size && (Str8HasPrefix(text, Str8Lit("->")) || Str8HasPrefix(text, Str8Lit("where ")) ||
                           Str8Match(Str8Suffix(before, 2), Str8Lit("->")));
}

String8 read_file(Arena *arena, String8 path, b32 *there) {
    FILE *f = fopen(Str8CStr(arena, path), "rb");
    *there = f != 0;
    String8List parts = { 0 };
    char buf[4096];
    size_t n = 0;
    while (f && (n = fread(buf, 1, sizeof(buf), f)) > 0)
        Str8ListPush(arena, &parts, Str8Copy(arena, Str8(buf, n)));
    if (f)
        fclose(f);
    return Str8ListJoin(arena, &parts, Str8Lit(""));
}

/* X.cbelt beside X.h or X.c: the same annotations without `//@`, for who
 * wants the code without them. `//` begins a comment */
void read_cbelt_file(Lint *l, SourceFile *f) {
    usize dot = Str8FindByteRev(f->name, '.');
    if (dot == STR8_NOT_FOUND)
        return;
    String8 stem = Str8Prefix(f->name, dot);
    String8 path = Str8Cat2(l->arena, stem, Str8Lit(".cbelt"));
    for (Seen *s = l->cbelt_files; s; s = s->next)
        if (Str8Match(s->text, path)) {
            f->beside = b_true;
            return;
        } /* X.h and X.c have one */
    b32 there = b_false, has_c = b_false;
    String8 rest = read_file(l->arena, path, &there);
    if (!there)
        return;
    f->beside = b_true;
    first_time(l->arena, &l->cbelt_files, path);
    String8 source = Str8Cat2(l->arena, stem, Str8Lit(".c"));
    ArenaTemp t = ScratchGet(&l->arena, 1);
    read_file(t.arena, source, &has_c);
    ScratchRelease(t);
    b32 absent = has_c && !Str8Match(source, l->path);

    String8 said = { 0 };
    u32 said_line = 0;
    for (u32 line = 1; rest.size; line++) {
        String8 text = Str8Eat(&rest, '\n');
        text = Str8Trim(Str8Prefix(text, Str8FindSubstr(text, Str8Lit("//"))));
        if (!text.size)
            continue;
        if (goes_on(said, text)) {
            said = Str8Cat3(l->arena, said, Str8Lit(" "), text);
            continue;
        }
        if (said.size)
            add_sig(l, path, said_line, 1, said)->absent = absent;
        said = text;
        said_line = line;
    }
    if (said.size)
        add_sig(l, path, said_line, 1, said)->absent = absent;
}

internal b32 define_is_live(Lint *l, SourceFile *f, u32 line) {
    for (DefineNode *d = l->defines; d; d = d->next)
        if (d->line == line && clang_File_isEqual(d->file, f->file))
            return b_true;
    return b_false;
}

/* what the preprocessor left out: the lines, in order */
typedef struct {
    CXSourceRangeList *ranges;
    unsigned at;
    u32 line0, line1;
} Skipped;

internal b32 is_skipped(Skipped *s, u32 line) {
    while (s->ranges && s->line1 < line && s->at < s->ranges->count) {
        CXSourceRange r = s->ranges->ranges[s->at++];
        clang_getSpellingLocation(clang_getRangeStart(r), 0, &s->line0, 0, 0);
        clang_getSpellingLocation(clang_getRangeEnd(r), 0, &s->line1, 0, 0);
    }
    return line > s->line0 && line < s->line1;
}

/* no line ends in it but with a backslash, as clang-format puts one before what is too long */
internal b32 is_one_directive(String8 s) {
    b32 goes_on = b_false;
    for (usize i = 0; i < s.size; i++) {
        u8 c = s.str[i];
        if (c == '\n' && !goes_on)
            return b_false;
        if (c != '\r')
            goes_on = c == '\\';
    }
    return b_true;
}

void read_tokens(Lint *l, SourceFile *f) {
    size_t size = 0;
    char const *file = clang_getFileContents(l->tu, f->file, &size);
    if (!file)
        return;
    CXSourceRange all = clang_getRange(clang_getLocationForOffset(l->tu, f->file, 0),
                                       clang_getLocationForOffset(l->tu, f->file, (unsigned)size));
    CXToken *toks = 0;
    unsigned count = 0;
    clang_tokenize(l->tu, all, &toks, &count);

    /* a header read twice, and not guarded, leaves out the second time what was there the first */
    b32 read_once = Str8Match(f->name, l->path) || clang_isFileMultipleIncludeGuarded(l->tu, f->file);
    Skipped skipped = { .ranges = read_once ? clang_getSkippedRanges(l->tu, f->file) : 0 };
    UnsafeRange *open = 0;
    String8 said = { 0 }; /* the annotation being read, over its lines */
    u32 said_line = 0, said_col = 0, said_last = 0, last_line = 1;
    for (unsigned i = 0; i < count; i++) {
        u32 line = 0, col = 0;
        clang_getSpellingLocation(clang_getTokenLocation(l->tu, toks[i]), 0, &line, &col, 0);
        last_line = line;
        String8 s = cx_string(l->arena, clang_getTokenSpelling(l->tu, toks[i]));
        if (is_skipped(&skipped, line)) {
            if (clang_getTokenKind(toks[i]) == CXToken_Identifier)
                first_time(l->arena, &l->skipped_names, s);
            continue;
        }
        if (clang_getTokenKind(toks[i]) == CXToken_Comment) {
            if (!Str8HasPrefix(s, Str8Lit("//@")))
                continue;
            String8 text = Str8Trim(Str8Skip(s, 3));
            if (line == said_last + 1 && goes_on(said, text)) {
                said = Str8Cat3(l->arena, said, Str8Lit(" "), text);
            } else {
                if (said.size)
                    add_sig(l, f->name, said_line, said_col, said);
                said = text.size ? text : Str8Lit("?");
                said_line = line;
                said_col = col;
            }
            said_last = line;
            continue;
        }
        if (!Str8Match(s, Str8Lit("#")) || i + 2 >= count)
            continue;
        String8 word = cx_string(l->arena, clang_getTokenSpelling(l->tu, toks[i + 1]));
        String8 name = cx_string(l->arena, clang_getTokenSpelling(l->tu, toks[i + 2]));
        if (!Str8Match(name, Str8Lit("CBELT_UNSAFE")))
            continue;
        if (Str8Match(word, Str8Lit("define")) && !open && define_is_live(l, f, line)) {
            open = PushStruct(l->arena, UnsafeRange);
            open->line0 = line;
            open->line1 = ~(u32)0;
            open->next = f->unsafe;
            f->unsafe = open;
            b32 is_said = i + 3 < count && clang_getTokenKind(toks[i + 3]) == CXToken_Literal;
            if (is_said) {
                unsigned from = 0, to = 0;
                clang_getSpellingLocation(clang_getTokenLocation(l->tu, toks[i + 2]), 0, 0, 0, &from);
                clang_getSpellingLocation(clang_getTokenLocation(l->tu, toks[i + 3]), 0, 0, 0, &to);
                is_said = is_one_directive((String8){ .str = (u8 *)file + from, .size = to - from });
            }
            if (f->opted && !is_said)
                report_at(l, f->name, line, col, "unsafe-reason",
                          Str8Lit("say why: #define CBELT_UNSAFE \"the reason\""));
        } else if (Str8Match(word, Str8Lit("undef")) && open) {
            open->line1 = line;
            open = 0;
        }
    }
    if (said.size)
        add_sig(l, f->name, said_line, said_col, said);
    clang_disposeTokens(l->tu, toks, count);
    if (skipped.ranges)
        clang_disposeSourceRangeList(skipped.ranges);

    if (open && f->opted && !Str8Match(f->name, l->path))
        report_at(l, f->name, open->line0, 1, "unsafe-open",
                  Str8Lit("a header ends what it begins: #undef CBELT_UNSAFE, or the next file's #define clashes"));

    if (f->opted && first_time(l->all, &l->counted, f->name)) {
        for (UnsafeRange *r = f->unsafe; r; r = r->next) {
            l->unsafe_ranges++;
            l->unsafe_lines += Min(r->line1, last_line) - r->line0 + 1;
        }
    }
}

b32 is_of_nothing(Lint *l, SigNode *n) {
    if (n->bound || n->absent || n->sig.error.size)
        return b_false;
    for (Seen *s = l->skipped_names; s; s = s->next)
        if (Str8Match(s->text, n->sig.name))
            return b_false;
    return b_true;
}

/* ---- types: a signature, its brands and regions taken off, is the C type ---- */

b32 is_int(CXType t) {
    return t.kind >= CXType_Bool && t.kind <= CXType_Int128;
}
internal b32 is_char(CXType t) {
    return t.kind == CXType_Char_S || t.kind == CXType_Char_U;
}
internal b32 is_signed(CXType t) {
    return t.kind >= CXType_Char_S;
}

b32 same_type(CXType a, CXType b) {
    a = clang_getUnqualifiedType(clang_getCanonicalType(a));
    b = clang_getUnqualifiedType(clang_getCanonicalType(b));
    /* u64 is unsigned long here and unsigned long long there */
    if (is_int(a) && is_int(b) && is_char(a) == is_char(b))
        return clang_Type_getSizeOf(a) == clang_Type_getSizeOf(b) && is_signed(a) == is_signed(b);
    return clang_equalTypes(a, b) != 0;
}

/* a parameter of an array type is a pointer to its elements: va_list */
internal b32 same_as_parameter(CXType named, CXType c) {
    CXType plain = clang_getCanonicalType(named);
    if (plain.kind == CXType_ConstantArray && c.kind == CXType_Pointer)
        return same_type(clang_getArrayElementType(plain), clang_getPointeeType(c));
    return same_type(named, c);
}

/* `T ptr` may be said of a void *: it is more than C knows, and brand.c holds
 * the callers to it. T must be something there is */
internal b32 tells_void(Lint *l, SigType *t, CXType pointee) {
    b32 is_const = b_false;
    for (; t->kind == SigType_Const || t->kind == SigType_Arg; t = t->inner)
        is_const |= t->kind == SigType_Const;
    if (pointee.kind != CXType_Void || is_const != (clang_isConstQualifiedType(pointee) != 0))
        return b_false;
    if (t->kind != SigType_Name)
        return b_false;
    b32 known = b_false;
    for (NamedType *n = l->types; n; n = n->next)
        known |= Str8Match(n->name, t->name);
    for (SigNode *n = l->sigs; n; n = n->next)
        known |= n->sig.kind == Sig_Type && Str8Match(n->sig.name, t->name);
    return known;
}

internal b32 names_c_type(Lint *l, String8 name, CXType c) {
    if (Str8Match(name, Str8Lit("bool"))) /* stdbool.h makes it a macro */
        return clang_getCanonicalType(c).kind == CXType_Bool;
    if (Str8Match(name, Str8Lit("unit")) || Str8Match(name, Str8Lit("never")))
        return c.kind == CXType_Void;
    ArenaTemp t = ScratchGet(&l->arena, 1);
    b32 same = Str8Match(cx_string(t.arena, clang_getTypeSpelling(clang_getUnqualifiedType(c))), name);
    ScratchRelease(t);
    for (NamedType *n = l->types; n && !same; n = n->next)
        same = Str8Match(n->name, name) && same_as_parameter(n->type, c);
    for (SigNode *n = l->sigs; n && same; n = n->next)
        if (n->sig.kind == Sig_Type && Str8HasPrefix(name, Str8Lit("struct ")) &&
            Str8Match(n->sig.name, Str8Skip(name, 7)))
            n->bound = b_true;
    return same;
}

b32 names_type(Lint *l, String8 name, CXType c) {
    for (SigNode *n = l->sigs; n; n = n->next) {
        if (n->sig.kind != Sig_Type || !n->sig.type || !Str8Match(n->sig.name, name))
            continue;
        for (SigType *in_c = n->sig.type; in_c; in_c = in_c->next)
            if (names_c_type(l, in_c->name, c))
                return b_true;
        return b_false;
    }
    return names_c_type(l, name, c);
}

b32 matches(Lint *l, SigType *t, CXType c, b32 top) {
    c = clang_getCanonicalType(c);
    b32 is_const = b_false;
    while (t->kind == SigType_Const || t->kind == SigType_Option || t->kind == SigType_Arg) {
        is_const |= t->kind == SigType_Const;
        t = t->inner;
    }
    if (!top && is_const != (clang_isConstQualifiedType(c) != 0))
        return b_false; /* on a parameter itself const says nothing to the caller */
    switch (t->kind) {
    case SigType_Name:
        return names_type(l, t->name, c);
    case SigType_Var:
        return c.kind == CXType_Void;
    case SigType_Ptr:
        /* a field that is an array: what it is where it is used */
        if (c.kind == CXType_ConstantArray)
            return matches(l, t->inner, clang_getArrayElementType(c), b_false);
        if (c.kind != CXType_Pointer)
            return b_false;
        return tells_void(l, t->inner, clang_getPointeeType(c)) ||
               matches(l, t->inner, clang_getPointeeType(c), b_false);
    case SigType_Fn: {
        if (c.kind == CXType_Pointer)
            c = clang_getCanonicalType(clang_getPointeeType(c));
        if (c.kind != CXType_FunctionProto || t->variadic != (clang_isFunctionTypeVariadic(c) != 0))
            return b_false;
        int n = clang_getNumArgTypes(c), i = 0;
        for (SigType *p = t->params; p; p = p->next, i++)
            if (i >= n || !matches(l, p, clang_getArgType(c, (unsigned)i), b_true))
                return b_false;
        return i == n && matches(l, t->inner, clang_getResultType(c), b_true);
    }
    default:
        return b_false;
    }
}

/* a C type as a signature would say it */
String8 type_said(Arena *arena, CXType c, b32 pointee) {
    /* a function declared by a typedef (CmdFn Cmd_Gc;): what that stands for */
    if (!pointee && c.kind != CXType_FunctionProto && clang_getCanonicalType(c).kind == CXType_FunctionProto)
        c = clang_getCanonicalType(c);
    if (c.kind == CXType_Void)
        return pointee ? Str8Lit("'a") : Str8Lit("unit");
    /* int a[4], as a parameter */
    CXType item = clang_getArrayElementType(c);
    if (item.kind != CXType_Invalid && !pointee)
        return Str8Cat2(arena, type_said(arena, clang_getUnqualifiedType(item), b_true),
                        clang_isConstQualifiedType(item) ? Str8Lit(" const ptr") : Str8Lit(" ptr"));
    if (c.kind == CXType_Pointer) {
        CXType in = clang_getPointeeType(c);
        enum CXTypeKind to = clang_getCanonicalType(in).kind;
        if (in.kind != CXType_Typedef && in.kind != CXType_Elaborated &&
            (to == CXType_FunctionProto || to == CXType_FunctionNoProto)) /* (A -> B) is a pointer already */
            return type_said(arena, clang_getCanonicalType(in), b_true);
        char const *k = clang_isConstQualifiedType(in) ? " const ptr" : " ptr";
        return Str8Cat2(arena, type_said(arena, clang_getUnqualifiedType(in), b_true), Str8C(k));
    }
    if (c.kind == CXType_FunctionProto || c.kind == CXType_FunctionNoProto) {
        String8List parts = { 0 };
        int n = clang_getNumArgTypes(c);
        for (int i = 0; i < n; i++)
            Str8ListPush(arena, &parts,
                         type_said(arena, clang_getUnqualifiedType(clang_getArgType(c, (unsigned)i)), b_false));
        if (clang_isFunctionTypeVariadic(c))
            Str8ListPush(arena, &parts, Str8Lit("..."));
        if (n <= 0)
            Str8ListPush(arena, &parts, Str8Lit("unit"));
        Str8ListPush(arena, &parts, type_said(arena, clang_getResultType(c), b_false));
        String8 s = Str8ListJoin(arena, &parts, Str8Lit(" -> "));
        return pointee ? Str8Cat3(arena, Str8Lit("("), s, Str8Lit(")")) : s;
    }
    if (is_int(c) && !is_char(c) && c.kind != CXType_Bool)
        return Str8F(arena, "%s%lld", is_signed(c) ? "i" : "u", clang_Type_getSizeOf(c) * 8);
    if (c.kind == CXType_Bool)
        return Str8Lit("bool");
    if (c.kind == CXType_Float || c.kind == CXType_Double)
        return Str8C(c.kind == CXType_Float ? "f32" : "f64");
    String8 name = cx_string(arena, clang_getTypeSpelling(clang_getUnqualifiedType(c)));
    /* uint32_t is u32, size_t u64 */
    CXType plain = clang_getUnqualifiedType(clang_getCanonicalType(c));
    if (is_int(plain) && Str8Match(Str8Suffix(name, 2), Str8Lit("_t")))
        return type_said(arena, plain, pointee);
    return name;
}

SigNode *find_sig(Lint *l, String8 name) {
    for (SigNode *n = l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Val && Str8Match(n->sig.name, name))
            return n;
    return 0;
}

/* ---- expressions ---- */

internal enum CXChildVisitResult take_child(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Children *out = data;
    if (out->count < ArrayCount(out->v))
        out->v[out->count] = c;
    out->count++;
    return CXChildVisit_Continue;
}

Children children_of(CXCursor c) {
    Children out = { 0 };
    clang_visitChildren(c, take_child, &out);
    return out;
}

/* without parentheses and what the compiler converts by itself */
CXCursor strip(CXCursor c) {
    for (;;) {
        enum CXCursorKind k = clang_getCursorKind(c);
        if (k != CXCursor_UnexposedExpr && k != CXCursor_ParenExpr)
            return c;
        Children in = children_of(c);
        if (in.count != 1)
            return c;
        c = in.v[0];
    }
}

/* 0, (void *)0, '\0' */
b32 is_zero(CXCursor c) {
    c = strip(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k == CXCursor_CStyleCastExpr) {
        Children in = children_of(c);
        return in.count > 0 && in.count <= ArrayCount(in.v) && is_zero(in.v[in.count - 1]);
    }
    if (k != CXCursor_IntegerLiteral && k != CXCursor_CharacterLiteral)
        return b_false;
    CXEvalResult r = clang_Cursor_Evaluate(c);
    b32 zero = r && clang_EvalResult_getKind(r) == CXEval_Int && clang_EvalResult_getAsLongLong(r) == 0;
    if (r)
        clang_EvalResult_dispose(r);
    return zero;
}

b32 is_pointer(CXType t) {
    return clang_getCanonicalType(t).kind == CXType_Pointer;
}

/* how c is written, -> and . and & alike: r.packs.lock, for &r->packs.lock */
String8 Path_Of(Lint *l, CXCursor c) {
    c = strip(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_DeclRefExpr)
        return cx_string(l->arena, clang_getCursorSpelling(c));
    if (k == CXCursor_UnaryOperator && clang_getCursorUnaryOperatorKind(c) == CXUnaryOperator_AddrOf)
        return Path_Of(l, in.v[0]);
    b32 is_index = k == CXCursor_ArraySubscriptExpr && in.count == 2;
    if ((k != CXCursor_MemberRefExpr && !is_index) || !in.count)
        return (String8){ 0 };
    String8 base = Path_Of(l, in.v[0]);
    String8 part = is_index ? Path_Of(l, in.v[1]) : cx_string(l->arena, clang_getCursorSpelling(c));
    if (!base.size || !part.size)
        return (String8){ 0 };
    return is_index ? Str8F(l->arena, "%.*s[%.*s]", Str8Expand(base), Str8Expand(part))
                    : Str8Cat3(l->arena, base, Str8Lit("."), part);
}

b32 Path_IsIn(String8 path, String8 outer) {
    if (!outer.size || !Str8HasPrefix(path, outer))
        return b_false;
    return path.size == outer.size || path.str[outer.size] == '.' || path.str[outer.size] == '[';
}

/* ---- what is declared ---- */

enum CXChildVisitResult gather(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Lint *l = data;
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k == CXCursor_InclusionDirective) {
        SourceFile *f = place_of(l, clang_getCursorLocation(c)).file;
        String8 name = cx_string(l->arena, clang_getCursorSpelling(c));
        if (f && Str8Match(Str8PathBase(name), Str8Lit("cbelt.h")))
            f->opted = b_true;
        file_of(l, clang_getIncludedFile(c));
    } else if (k == CXCursor_MacroDefinition) {
        ArenaTemp t = ScratchGet(&l->arena, 1);
        if (Str8Match(cx_string(t.arena, clang_getCursorSpelling(c)), Str8Lit("CBELT_UNSAFE"))) {
            DefineNode *d = PushStruct(l->arena, DefineNode);
            clang_getExpansionLocation(clang_getCursorLocation(c), &d->file, &d->line, 0, 0);
            d->next = l->defines;
            l->defines = d;
        }
        ScratchRelease(t);
    } else if (k == CXCursor_TypedefDecl || (k == CXCursor_StructDecl && clang_isCursorDefinition(c))) {
        NamedType *n = PushStruct(l->arena, NamedType);
        n->name = cx_string(l->arena, clang_getCursorSpelling(c));
        if (k == CXCursor_StructDecl)
            n->name = Str8Cat2(l->arena, Str8Lit("struct "), n->name);
        n->at = c;
        n->type = clang_getCursorType(c);
        n->next = l->types;
        l->types = n;
    }
    return CXChildVisit_Continue;
}

enum CXChildVisitResult bind_sigs(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Lint *l = data;
    if (clang_getCursorKind(c) != CXCursor_FunctionDecl)
        return CXChildVisit_Continue;
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(c));
    CXType type = clang_getCursorType(c);
    for (SigNode *n = l->sigs; n; n = n->next) {
        if (n->sig.kind != Sig_Val || !Str8Match(n->sig.name, name) || n->bound)
            continue;
        n->bound = b_true;
        if (!n->sig.error.size && !matches(l, n->sig.type, type, b_true))
            report_at(l, n->file, n->line, n->col, "signature",
                      Str8F(t.arena, "not the C type of '%.*s', which is: %.*s", Str8Expand(name),
                            Str8Expand(type_said(t.arena, type, b_false))));
        SigNode *first = find_sig(l, name);
        if (first != n && !Str8Match(first->text, n->text))
            report_at(l, first->file, first->line, first->col, "signature",
                      Str8F(t.arena, "'%.*s' has another signature at %.*s:%u", Str8Expand(name), Str8Expand(n->file),
                            n->line));
    }
    ScratchRelease(t);
    return CXChildVisit_Continue;
}
