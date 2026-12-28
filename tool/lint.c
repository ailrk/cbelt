/*
 * cbelt lint: docs/rules.md, checked on the syntax tree clang makes.
 *
 *   cbelt lint FILE.c... [-- CLANG-ARGS]
 *
 * Exit code: 0 nothing found, 1 something found, 2 it could not look.
 *
 * Each file is parsed as a compiler would. What is looked at: the file and
 * all it includes that themselves include cbelt.h. For each cursor:
 * where it lands in the file decides whether it is in unsafe; where it is
 * spelled decides whether it is the library's own (a macro of cbelt.h).
 */
#define _GNU_SOURCE /* popen, asprintf's friends */
#include "sig.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#include <clang-c/Index.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct UnsafeRange UnsafeRange;
struct UnsafeRange {
    UnsafeRange *next;
    u32 line0, line1; /* the #define's, the #undef's (or past the end) */
};

typedef struct SourceFile SourceFile;
struct SourceFile {
    SourceFile *next;
    CXFile file;
    String8 name;
    b32 opted;   /* it includes cbelt.h itself */
    b32 library; /* it is cbelt.h */
    UnsafeRange *unsafe;
    u32 unsafe_lines;
};

typedef struct SigNode SigNode;
struct SigNode {
    SigNode *next;
    Sig sig;
    String8 text;
    SourceFile *file;
    u32 line, col;
    b32 bound; /* a declaration was found for it */
};

typedef struct NamedType NamedType;
struct NamedType {
    NamedType *next;
    String8 name;
    CXType type;
};

/* #define CBELT_UNSAFE that the preprocessor really read, not under #if 0 */
typedef struct DefineNode DefineNode;
struct DefineNode {
    DefineNode *next;
    CXFile file;
    u32 line;
};

typedef struct Seen Seen;
struct Seen {
    Seen *next;
    String8 text;
};

typedef struct {
    Arena *all;   /* over all files: what was said already */
    Arena *arena; /* this file's */
    CXTranslationUnit tu;
    SourceFile *files;
    SigNode *sigs;
    NamedType *types;
    DefineNode *defines;
    Seen *seen, *counted;
    u32 found, unsafe_lines, unsafe_ranges;
} Lint;

internal String8 cx_string(Arena *arena, CXString s) {
    char const *c = clang_getCString(s);
    String8 r = c ? Str8Copy(arena, Str8C(c)) : Str8(0, 0);
    clang_disposeString(s);
    return r;
}

internal b32 has_substr(String8 s, String8 what) {
    return Str8FindSubstr(s, what) != STR8_NOT_FOUND;
}

/* ---- saying ---- */

internal b32 first_time(Arena *arena, Seen **seen, String8 text) {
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
internal void report_at(Lint *l, String8 file, u32 line, u32 col, char const *rule, String8 what) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 text = Str8F(t.arena, "%.*s:%u:%u: error: %.*s [%s]", Str8Expand(file), line, col, Str8Expand(what), rule);
    if (first_time(l->all, &l->seen, text)) {
        printf("%.*s\n", Str8Expand(text));
        l->found++;
    }
    ScratchRelease(t);
}

/* ---- files ---- */

internal SourceFile *file_of(Lint *l, CXFile file) {
    if (!file)
        return 0;
    for (SourceFile *f = l->files; f; f = f->next)
        if (clang_File_isEqual(f->file, file))
            return f;
    SourceFile *f = PushStruct(l->arena, SourceFile);
    f->file = file;
    f->name = cx_string(l->arena, clang_getFileName(file));
    f->library = Str8Match(Str8PathBase(f->name), Str8Lit("cbelt.h"));
    f->next = l->files;
    l->files = f;
    return f;
}

typedef struct {
    SourceFile *file;
    u32 line, col;
} Place;

/* where it lands: a macro's own text is where the macro is used, its arguments are where they stand */
internal Place place_of(Lint *l, CXSourceLocation loc) {
    CXFile file = 0;
    Place p = { 0 };
    clang_getFileLocation(loc, &file, &p.line, &p.col, 0);
    p.file = file_of(l, file);
    return p;
}

internal b32 spelled_in_library(Lint *l, CXSourceLocation loc) {
    CXFile file = 0;
    clang_getSpellingLocation(loc, &file, 0, 0, 0);
    SourceFile *f = file_of(l, file);
    return f && f->library;
}

/* a function CBELT_SLICE makes: written in cbelt.h, but landing elsewhere */
internal b32 made_by_library(Lint *l, CXCursor fn) {
    CXSourceLocation start = clang_getRangeStart(clang_getCursorExtent(fn));
    SourceFile *f = place_of(l, start).file;
    return f && !f->library && spelled_in_library(l, start);
}

internal b32 is_unsafe(SourceFile *f, u32 line) {
    for (UnsafeRange *r = f->unsafe; r; r = r->next)
        if (line >= r->line0 && line <= r->line1)
            return b_true;
    return b_false;
}

internal void report(Lint *l, CXCursor c, char const *rule, String8 what) {
    Place p = place_of(l, clang_getCursorLocation(c));
    report_at(l, p.file->name, p.line, p.col, rule, what);
}

/* ---- comments and unsafe ranges: read from the tokens ---- */

internal void add_sig(Lint *l, SourceFile *f, u32 line, u32 col, String8 text) {
    SigNode *n = PushStruct(l->arena, SigNode);
    n->file = f;
    n->line = line;
    n->col = col;
    n->text = text;
    n->sig = Sig_Parse(l->arena, text);
    n->next = l->sigs;
    l->sigs = n;
    if (n->sig.error.size)
        report_at(l, f->name, line, col, "signature", n->sig.error);
}

internal b32 define_is_live(Lint *l, SourceFile *f, u32 line) {
    for (DefineNode *d = l->defines; d; d = d->next)
        if (d->line == line && clang_File_isEqual(d->file, f->file))
            return b_true;
    return b_false;
}

internal void read_tokens(Lint *l, SourceFile *f) {
    size_t size = 0;
    if (!clang_getFileContents(l->tu, f->file, &size))
        return;
    CXSourceRange all = clang_getRange(clang_getLocationForOffset(l->tu, f->file, 0),
                                       clang_getLocationForOffset(l->tu, f->file, (unsigned)size));
    CXToken *toks = 0;
    unsigned count = 0;
    clang_tokenize(l->tu, all, &toks, &count);

    UnsafeRange *open = 0;
    String8 said = { 0 }; /* the annotation being read, over its lines */
    u32 said_line = 0, said_col = 0, said_last = 0, last_line = 1;
    for (unsigned i = 0; i < count; i++) {
        u32 line = 0, col = 0;
        clang_getSpellingLocation(clang_getTokenLocation(l->tu, toks[i]), 0, &line, &col, 0);
        last_line = line;
        String8 s = cx_string(l->arena, clang_getTokenSpelling(l->tu, toks[i]));
        if (clang_getTokenKind(toks[i]) == CXToken_Comment) {
            if (!Str8HasPrefix(s, Str8Lit("//@")))
                continue;
            String8 text = Str8Trim(Str8Skip(s, 3));
            b32 starts = Str8HasPrefix(text, Str8Lit("val ")) || Str8HasPrefix(text, Str8Lit("type "));
            if (said.size && !starts && line == said_last + 1) {
                said = Str8Cat3(l->arena, said, Str8Lit(" "), text);
            } else {
                if (said.size)
                    add_sig(l, f, said_line, said_col, said);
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
            u32 next_line = 0;
            CXTokenKind kind = CXToken_Punctuation;
            if (i + 3 < count) {
                clang_getSpellingLocation(clang_getTokenLocation(l->tu, toks[i + 3]), 0, &next_line, 0, 0);
                kind = clang_getTokenKind(toks[i + 3]);
            }
            if (f->opted && (next_line != line || kind != CXToken_Literal))
                report_at(l, f->name, line, col, "unsafe-reason",
                          Str8Lit("say why: #define CBELT_UNSAFE \"the reason\""));
        } else if (Str8Match(word, Str8Lit("undef")) && open) {
            open->line1 = line;
            open = 0;
        }
    }
    if (said.size)
        add_sig(l, f, said_line, said_col, said);
    clang_disposeTokens(l->tu, toks, count);

    if (f->opted && first_time(l->all, &l->counted, f->name)) {
        for (UnsafeRange *r = f->unsafe; r; r = r->next) {
            l->unsafe_ranges++;
            l->unsafe_lines += Min(r->line1, last_line) - r->line0 + 1;
        }
    }
}

/* ---- types: a signature, its brands and regions taken off, is the C type ---- */

internal b32 is_int(CXType t) {
    return t.kind >= CXType_Bool && t.kind <= CXType_Int128;
}
internal b32 is_char(CXType t) {
    return t.kind == CXType_Char_S || t.kind == CXType_Char_U;
}
internal b32 is_signed(CXType t) {
    return t.kind >= CXType_Char_S;
}

internal b32 same_type(CXType a, CXType b) {
    a = clang_getUnqualifiedType(clang_getCanonicalType(a));
    b = clang_getUnqualifiedType(clang_getCanonicalType(b));
    /* u64 is unsigned long here and unsigned long long there */
    if (is_int(a) && is_int(b) && is_char(a) == is_char(b))
        return clang_Type_getSizeOf(a) == clang_Type_getSizeOf(b) && is_signed(a) == is_signed(b);
    return clang_equalTypes(a, b) != 0;
}

internal b32 names_type(Lint *l, String8 name, CXType c) {
    if (Str8Match(name, Str8Lit("unit")))
        return c.kind == CXType_Void;
    ArenaTemp t = ScratchGet(&l->arena, 1);
    b32 same = Str8Match(cx_string(t.arena, clang_getTypeSpelling(clang_getUnqualifiedType(c))), name);
    ScratchRelease(t);
    for (NamedType *n = l->types; n && !same; n = n->next)
        same = Str8Match(n->name, name) && same_type(n->type, c);
    return same;
}

internal b32 matches(Lint *l, SigType *t, CXType c, b32 top) {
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
        return c.kind == CXType_Pointer && matches(l, t->inner, clang_getPointeeType(c), b_false);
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
internal String8 type_said(Arena *arena, CXType c, b32 pointee) {
    if (c.kind == CXType_Void)
        return pointee ? Str8Lit("'a") : Str8Lit("unit");
    if (c.kind == CXType_Pointer) {
        CXType in = clang_getPointeeType(c);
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
    if (c.kind == CXType_Float || c.kind == CXType_Double)
        return Str8C(c.kind == CXType_Float ? "f32" : "f64");
    return cx_string(arena, clang_getTypeSpelling(clang_getUnqualifiedType(c)));
}

internal SigNode *find_sig(Lint *l, String8 name) {
    for (SigNode *n = l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Val && Str8Match(n->sig.name, name))
            return n;
    return 0;
}

/* ---- expressions ---- */

typedef struct {
    CXCursor v[4];
    u32 count;
} Children;

internal enum CXChildVisitResult take_child(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Children *out = data;
    if (out->count < ArrayCount(out->v))
        out->v[out->count] = c;
    out->count++;
    return CXChildVisit_Continue;
}

internal Children children_of(CXCursor c) {
    Children out = { 0 };
    clang_visitChildren(c, take_child, &out);
    return out;
}

/* without parentheses and what the compiler converts by itself */
internal CXCursor strip(CXCursor c) {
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
internal b32 is_zero(CXCursor c) {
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

internal b32 is_pointer(CXType t) {
    return clang_getCanonicalType(t).kind == CXType_Pointer;
}

internal b32 is_counted(CXType t) {
    ArenaTemp s = ScratchGet(0, 0);
    b32 yes = has_substr(cx_string(s.arena, clang_getTypeSpelling(t)), Str8Lit("counted_by"));
    ScratchRelease(s);
    return yes;
}

internal enum CXVisitorResult look_counted(CXCursor field, CXClientData data) {
    b32 *yes = data;
    *yes |= is_counted(clang_getCursorType(field));
    return *yes ? CXVisit_Break : CXVisit_Continue;
}

/* a struct with a pointer that knows its count */
internal b32 is_slice(CXType t) {
    b32 yes = b_false;
    t = clang_getCanonicalType(t);
    if (t.kind == CXType_Record)
        clang_Type_visitFields(t, look_counted, &yes);
    return yes;
}

/* s.v or s.count of a slice */
internal b32 is_slice_field(CXCursor c) {
    c = strip(c);
    if (clang_getCursorKind(c) != CXCursor_MemberRefExpr)
        return b_false;
    return is_slice(clang_getCursorType(clang_getCursorSemanticParent(clang_getCursorReferenced(c))));
}

internal b32 is_banned_function(String8 name) {
    static char const *const names[] = {
        "malloc",   "calloc",  "realloc", "free",    "alloca",    "aligned_alloc", "strdup",  "strndup",
        "memcpy",   "memmove", "memset",  "strcpy",  "strncpy",   "strcat",        "strncat", "sprintf",
        "vsprintf", "gets",    "setjmp",  "_setjmp", "sigsetjmp", "__sigsetjmp",   "longjmp", "siglongjmp",
    };
    if (Str8HasPrefix(name, Str8Lit("__builtin_")))
        name = Str8Skip(name, 10);
    for (u32 i = 0; i < ArrayCount(names); i++)
        if (Str8Match(name, Str8C(names[i])))
            return b_true;
    return b_false;
}

internal void check_function_use(Lint *l, CXCursor c, CXCursor fn) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(fn));
    if (is_banned_function(name))
        report(l, c, "banned-call", Str8F(t.arena, "'%.*s' is not for safe code", Str8Expand(name)));
    else if (!Str8HasPrefix(name, Str8Lit("__builtin_")) && !find_sig(l, name) && !made_by_library(l, fn))
        report(l, c, "no-signature",
               Str8F(t.arena, "'%.*s' has no signature; from its C type: //@ val %.*s : %.*s", Str8Expand(name),
                     Str8Expand(name), Str8Expand(type_said(t.arena, clang_getCursorType(fn), b_false))));
    ScratchRelease(t);
}

internal void check_index(Lint *l, CXCursor c) {
    Children in = children_of(c);
    if (in.count != 2)
        return;
    CXCursor base = strip(is_pointer(clang_getCursorType(in.v[0])) ? in.v[0] : in.v[1]); /* i[p], too */
    CXType type = clang_getCursorType(base);
    if (clang_getCanonicalType(type).kind == CXType_ConstantArray || is_counted(type))
        return;
    report(l, c, "bare-index", Str8Lit("indexing a bare pointer, whose length nobody knows; index a slice (s.v[i])"));
}

internal void check_cast(Lint *l, CXCursor c) {
    CXType to = clang_getCursorType(c);
    Children in = children_of(c);
    if (!is_pointer(to) || !in.count || in.count > ArrayCount(in.v))
        return;
    CXCursor what = in.v[in.count - 1]; /* before it: the type's name */
    CXType from = clang_getCursorType(strip(what));
    if (is_zero(what))
        return;
    CXType pt = clang_getPointeeType(clang_getCanonicalType(to));
    CXType pf = clang_getPointeeType(clang_getCanonicalType(from));
    if (is_pointer(from) && same_type(pt, pf) && clang_isConstQualifiedType(pt) >= clang_isConstQualifiedType(pf))
        return;
    report(l, c, "pointer-cast",
           is_pointer(from) ? Str8Lit("a cast from one pointer type to another")
                            : Str8Lit("a cast of something else to a pointer"));
}

/* void * becomes any pointer without a cast in C */
internal void check_implicit(Lint *l, CXCursor c) {
    CXType to = clang_getCanonicalType(clang_getCursorType(c));
    Children in = children_of(c);
    if (in.count != 1 || to.kind != CXType_Pointer || clang_getPointeeType(to).kind == CXType_Void)
        return;
    CXType from = clang_getCanonicalType(clang_getCursorType(in.v[0]));
    if (from.kind == CXType_Pointer && clang_getPointeeType(from).kind == CXType_Void && !is_zero(in.v[0]))
        report(l, c, "pointer-cast", Str8Lit("a void * becomes a pointer to something"));
}

internal void check_init(Lint *l, CXCursor c) {
    if (!is_slice(clang_getCursorType(c)))
        return;
    Children in = children_of(c);
    b32 zero = in.count <= ArrayCount(in.v);
    for (u32 i = 0; i < in.count && zero; i++)
        zero = clang_getCursorKind(in.v[i]) == CXCursor_MemberRef || is_zero(in.v[i]);
    if (!zero)
        report(l, c, "forged-slice", Str8Lit("a slice or string put together by hand; its count may be wrong"));
}

internal void check_operator(Lint *l, CXCursor c, enum CXCursorKind kind) {
    Children in = children_of(c);
    if (!in.count)
        return;
    b32 changes = b_false, steps = b_false;
    if (kind == CXCursor_UnaryOperator) {
        enum CXUnaryOperatorKind op = clang_getCursorUnaryOperatorKind(c);
        steps = op == CXUnaryOperator_PostInc || op == CXUnaryOperator_PostDec || op == CXUnaryOperator_PreInc ||
                op == CXUnaryOperator_PreDec;
        changes = steps || op == CXUnaryOperator_AddrOf;
    } else {
        enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(c);
        steps = op == CXBinaryOperator_Add || op == CXBinaryOperator_Sub || op == CXBinaryOperator_AddAssign ||
                op == CXBinaryOperator_SubAssign;
        changes = kind == CXCursor_CompoundAssignOperator || op == CXBinaryOperator_Assign;
    }
    /* p - q is a number, and harmless */
    if (steps && is_pointer(clang_getCursorType(c)))
        report(l, c, "pointer-arithmetic", Str8Lit("arithmetic on a pointer; use a slice"));
    else if (changes && is_slice_field(in.v[0]))
        report(l, c, "forged-slice", Str8Lit("a field of a slice or string changed by hand; its count may be wrong"));
}

/* ---- walking ---- */

internal enum CXChildVisitResult gather(CXCursor c, CXCursor parent, CXClientData data) {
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
    } else if (k == CXCursor_TypedefDecl) {
        NamedType *n = PushStruct(l->arena, NamedType);
        n->name = cx_string(l->arena, clang_getCursorSpelling(c));
        n->type = clang_getCursorType(c);
        n->next = l->types;
        l->types = n;
    }
    return CXChildVisit_Continue;
}

internal enum CXChildVisitResult bind_sigs(CXCursor c, CXCursor parent, CXClientData data) {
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
            report_at(l, n->file->name, n->line, n->col, "signature",
                      Str8F(t.arena, "not the C type of '%.*s', which is: %.*s", Str8Expand(name),
                            Str8Expand(type_said(t.arena, type, b_false))));
        SigNode *first = find_sig(l, name);
        if (first != n && !Str8Match(first->text, n->text))
            report_at(l, first->file->name, first->line, first->col, "signature",
                      Str8F(t.arena, "'%.*s' has another signature at %.*s:%u", Str8Expand(name),
                            Str8Expand(n->file->name), n->line));
    }
    ScratchRelease(t);
    return CXChildVisit_Continue;
}

internal enum CXChildVisitResult check(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Lint *l = data;
    enum CXCursorKind k = clang_getCursorKind(c);
    CXSourceLocation loc = clang_getCursorLocation(c);
    Place p = place_of(l, loc);
    if (k == CXCursor_MacroExpansion) {
        if (p.file && p.file->opted && !is_unsafe(p.file, p.line)) {
            ArenaTemp t = ScratchGet(&l->arena, 1);
            if (Str8Match(cx_string(t.arena, clang_getCursorSpelling(c)), Str8Lit("Str8")))
                report(l, c, "forged-slice", Str8Lit("Str8(p, n) trusts n; use Str8Lit, Str8F or slicing"));
            ScratchRelease(t);
        }
        return CXChildVisit_Continue;
    }
    if (clang_isPreprocessing(k))
        return CXChildVisit_Continue;
    /* p[i] begins where p does, which a macro of the library may have written: PushArray(...)[i] */
    CXSourceLocation written = k == CXCursor_ArraySubscriptExpr ? clang_getRangeEnd(clang_getCursorExtent(c)) : loc;
    /* an unsafe function may still have safe lines in it: go on inside */
    if (!p.file || !p.file->opted || is_unsafe(p.file, p.line) || spelled_in_library(l, written))
        return CXChildVisit_Recurse;
    switch (k) {
    case CXCursor_DeclRefExpr: {
        CXCursor to = clang_getCursorReferenced(c);
        if (clang_getCursorKind(to) == CXCursor_FunctionDecl)
            check_function_use(l, c, to);
    } break;
    case CXCursor_ArraySubscriptExpr:
        check_index(l, c);
        break;
    case CXCursor_CStyleCastExpr:
        check_cast(l, c);
        break;
    case CXCursor_UnexposedExpr:
        check_implicit(l, c);
        break;
    case CXCursor_InitListExpr:
        check_init(l, c);
        break;
    case CXCursor_UnaryOperator:
    case CXCursor_BinaryOperator:
    case CXCursor_CompoundAssignOperator:
        check_operator(l, c, k);
        break;
    case CXCursor_UnionDecl:
        report(l, c, "union", Str8Lit("a union says nothing of which member is there"));
        break;
    case CXCursor_GotoStmt:
    case CXCursor_IndirectGotoStmt:
        report(l, c, "goto", Str8Lit("goto; use return or a helper function"));
        break;
    case CXCursor_GCCAsmStmt:
    case CXCursor_MSAsmStmt:
        report(l, c, "asm", Str8Lit("inline assembly"));
        break;
    default:
        break;
    }
    return CXChildVisit_Recurse;
}

/* false: it could not be parsed */
internal b32 lint_file(Lint *l, CXIndex index, char const *path, char const *const *args, int nargs) {
    unsigned options = CXTranslationUnit_DetailedPreprocessingRecord;
    enum CXErrorCode err = clang_parseTranslationUnit2(index, path, args, nargs, 0, 0, options, &l->tu);
    if (err != CXError_Success) {
        fprintf(stderr, "cbelt: %s: clang could not read it\n", path);
        return b_false;
    }
    b32 ok = b_true;
    for (unsigned i = 0; i < clang_getNumDiagnostics(l->tu); i++) {
        CXDiagnostic d = clang_getDiagnostic(l->tu, i);
        if (clang_getDiagnosticSeverity(d) >= CXDiagnostic_Error) {
            String8 s = cx_string(l->arena, clang_formatDiagnostic(d, clang_defaultDiagnosticDisplayOptions()));
            fprintf(stderr, "%.*s\n", Str8Expand(s));
            ok = b_false;
        }
        clang_disposeDiagnostic(d);
    }
    if (ok) {
        CXCursor root = clang_getTranslationUnitCursor(l->tu);
        clang_visitChildren(root, gather, l);
        SourceFile *main_file = file_of(l, clang_getFile(l->tu, path));
        if (main_file && !main_file->opted)
            fprintf(stderr, "cbelt: %s does not include cbelt.h itself: not looked at\n", path);
        for (SourceFile *f = l->files; f; f = f->next)
            if (f->opted || f->library)
                read_tokens(l, f);
        clang_visitChildren(root, bind_sigs, l);
        for (SigNode *n = l->sigs; n; n = n->next)
            if (n->sig.kind == Sig_Val && !n->bound && !n->sig.error.size)
                report_at(l, n->file->name, n->line, n->col, "signature", Str8Lit("no function of that name here"));
        clang_visitChildren(root, check, l);
    }
    clang_disposeTranslationUnit(l->tu);
    return ok;
}

/* where the compiler finds its own headers and libc's: it says so itself */
internal void system_includes(Arena *arena, String8List *args) {
    char const *cc = getenv("CBELT_CLANG");
    char *cmd = Str8CStr(arena, Str8F(arena, "%s -E -x c -v /dev/null 2>&1 >/dev/null", cc ? cc : "clang"));
    FILE *f = popen(cmd, "r");
    if (!f)
        return;
    char line[4096];
    b32 in = b_false;
    while (fgets(line, sizeof(line), f)) {
        String8 s = Str8C(line);
        if (Str8HasPrefix(s, Str8Lit("#include <...>"))) {
            in = b_true;
        } else if (Str8HasPrefix(s, Str8Lit("End of search"))) {
            in = b_false;
        } else if (in) {
            Str8ListPush(arena, args, Str8Lit("-isystem"));
            Str8ListPush(arena, args, Str8Copy(arena, Str8Trim(s)));
        }
    }
    pclose(f);
}

internal int usage(void) {
    fprintf(stderr, "usage: cbelt lint FILE.c... [-- CLANG-ARGS]\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc < 3 || strcmp(argv[1], "lint") != 0)
        return usage();
    Arena *all = ArenaAlloc(GB(4));
    int files_end = 2;
    while (files_end < argc && strcmp(argv[files_end], "--") != 0)
        files_end++;
    if (files_end == 2)
        return usage();

    String8List list = { 0 };
    for (int i = files_end + 1; i < argc; i++) {
        String8 a = Str8C(argv[i]);
        if (has_substr(a, Str8Lit("CBELT_UNSAFE"))) {
            fprintf(stderr, "cbelt: CBELT_UNSAFE belongs in the file it is for, not in the arguments\n");
            return 2;
        }
        Str8ListPush(all, &list, a);
    }
    system_includes(all, &list);
    char const **args = PushArray(all, char const *, list.node_count + 1);
    int nargs = 0;
    for (String8Node *n = list.first; n; n = n->next)
        args[nargs++] = Str8CStr(all, n->string);

    CXIndex index = clang_createIndex(0, 0);
    Lint total = { .all = all };
    b32 ok = b_true;
    Arena *arena = ArenaAlloc(GB(4));
    for (int i = 2; i < files_end; i++) {
        Lint l = { .all = all,
                   .arena = arena,
                   .seen = total.seen,
                   .counted = total.counted,
                   .found = total.found,
                   .unsafe_lines = total.unsafe_lines,
                   .unsafe_ranges = total.unsafe_ranges };
        ok &= lint_file(&l, index, argv[i], args, nargs);
        total = l;
        ArenaClear(arena);
    }
    clang_disposeIndex(index);
    printf("cbelt: %u found; unsafe: %u lines in %u places\n", total.found, total.unsafe_lines, total.unsafe_ranges);
    return !ok ? 2 : total.found ? 1 : 0;
}
