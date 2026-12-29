/*
 * The rules of docs/rules.md, each on the kind of cursor it is about.
 *
 * For each cursor: where it lands in the file decides whether it is in
 * unsafe; where it is spelled decides whether it is the library's own (a
 * macro of cbelt.h).
 */
#include "lint.h"
#include <cbelt.h>
#include "names.h"

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

b32 Lint_IsCounted(CXType t) {
    ArenaTemp s = ScratchGet(0, 0);
    b32 yes = has_substr(cx_string(s.arena, clang_getTypeSpelling(t)), Str8Lit("counted_by"));
    ScratchRelease(s);
    return yes;
}

typedef struct {
    CXCursor field; /* null: is any of them guarded? */
    b32 yes;
} Guard;

/* the name of the field that says how many a pointer has; empty: none does */
internal String8 count_of(Arena *arena, CXCursor field) {
    String8 type = cx_string(arena, clang_getTypeSpelling(clang_getCursorType(field)));
    usize at = Str8FindSubstr(type, Str8Lit("counted_by("));
    if (at == STR8_NOT_FOUND)
        return (String8){ 0 };
    String8 rest = Str8Skip(type, at + Str8Lit("counted_by(").size);
    return Str8Trim(Str8Eat(&rest, ')'));
}

/* field: is it a pointer that knows its count, or that count? */
internal enum CXVisitorResult look_guarded(CXCursor f, CXClientData data) {
    Guard *g = data;
    ArenaTemp t = ScratchGet(0, 0);
    String8 count = count_of(t.arena, f);
    if (count.size) {
        g->yes |= clang_Cursor_isNull(g->field) || clang_equalCursors(g->field, f) ||
                  Str8Match(count, cx_string(t.arena, clang_getCursorSpelling(g->field)));
    }
    ScratchRelease(t);
    return g->yes ? CXVisit_Break : CXVisit_Continue;
}

/* a struct with a pointer that knows its count */
internal b32 is_slice(CXType t) {
    Guard g = { .field = clang_getNullCursor() };
    t = clang_getCanonicalType(t);
    if (t.kind == CXType_Record)
        clang_Type_visitFields(t, look_guarded, &g);
    return g.yes;
}

/* a field safe code must not change: s.v, s.count. Other fields of a struct
 * that has such a pair are free, but not of one cbelt made (an array's cap) */
internal b32 is_guarded(Lint *l, CXCursor field) {
    CXCursor record = clang_getCursorSemanticParent(field);
    CXType t = clang_getCanonicalType(clang_getCursorType(record));
    if (t.kind != CXType_Record || !is_slice(t))
        return b_false;
    if (spelled_in_library(l, clang_getCursorLocation(field)))
        return b_true;
    Guard g = { .field = field };
    clang_Type_visitFields(t, look_guarded, &g);
    return g.yes;
}

internal b32 is_slice_field(Lint *l, CXCursor c) {
    c = strip(c);
    return clang_getCursorKind(c) == CXCursor_MemberRefExpr && is_guarded(l, clang_getCursorReferenced(c));
}

internal b32 is_banned_function(String8 name) {
    static char const *const names[] = {
        "malloc",   "calloc", "realloc", "free",    "alloca",    "aligned_alloc", "strdup",  "strndup",    "memcpy",
        "memcmp",   "memchr", "memmove", "memset",  "strcpy",    "strncpy",       "strcat",  "strncat",    "sprintf",
        "vsprintf", "gets",   "setjmp",  "_setjmp", "sigsetjmp", "__sigsetjmp",   "longjmp", "siglongjmp",
    };
    if (Str8HasPrefix(name, Str8Lit("__builtin_")))
        name = Str8Skip(name, 10);
    for (u32 i = 0; i < ArrayCount(names); i++)
        if (Str8Match(name, Str8C(names[i])))
            return b_true;
    return b_false;
}

internal char const *heap_instead(String8 name) {
    static char const *const names[] = { "malloc", "calloc", "realloc", "free" };
    for (u32 i = 0; i < ArrayCount(names); i++)
        if (Str8Match(name, Str8C(names[i])))
            return ": an arena, HeapNew and HeapRelease, or HeapArray";
    return "";
}

/* once for each function: where it is declared, else where it is first used */
internal void report_no_signature(Lint *l, CXCursor at, CXCursor fn) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(fn));
    if (first_time(l->arena, &l->unsigned_functions, name)) {
        String8 type = type_said(t.arena, clang_getCursorType(fn), b_false);
        report(l, at, "no-signature",
               Str8F(t.arena, "'%.*s' has no signature; from its C type: %.*s : %.*s", Str8Expand(name),
                     Str8Expand(name), Str8Expand(type)));
    }
    ScratchRelease(t);
}

/* every function has one, in unsafe, too; but for main, whose type is C's,
 * and for what Slice makes */
internal void check_function(Lint *l, CXCursor fn) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(fn));
    b32 needs_none = Str8Match(name, Str8Lit("main")) || made_by_library(l, fn);
    if (!needs_none && !find_sig(l, name))
        report_no_signature(l, fn, fn);
    ScratchRelease(t);
}

internal void check_function_use(Lint *l, CXCursor c, CXCursor fn) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(fn));
    SigNode *sig = find_sig(l, name);
    b32 is_builtin = Str8HasPrefix(name, Str8Lit("__builtin_"));
    if (is_banned_function(name))
        report(l, c, "banned-call",
               Str8F(t.arena, "'%.*s' is not for safe code%s", Str8Expand(name), heap_instead(name)));
    else if (sig && sig->sig.unsafe)
        report(l, c, "unsafe-call", Str8F(t.arena, "'%.*s' is unsafe to call", Str8Expand(name)));
    else if (!sig && !is_builtin && !made_by_library(l, fn))
        report_no_signature(l, c, fn);
    ScratchRelease(t);
}

internal void check_index(Lint *l, CXCursor c) {
    Children in = children_of(c);
    if (in.count != 2)
        return;
    CXCursor base = strip(is_pointer(clang_getCursorType(in.v[0])) ? in.v[0] : in.v[1]); /* i[p], too */
    CXType type = clang_getCursorType(base);
    if (clang_getCanonicalType(type).kind == CXType_ConstantArray || Lint_IsCounted(type))
        return;
    report(l, c, "bare-index", Str8Lit("indexing a bare pointer, whose length nobody knows; index a slice (s.v[i])"));
}

/* c is a parameter that C takes as void *, and whose signature says it is a `to` */
internal b32 is_told(Lint *l, CXCursor c, CXType to) {
    c = strip(c);
    CXCursor param = clang_getCursorReferenced(c);
    if (clang_getCursorKind(c) != CXCursor_DeclRefExpr || clang_getCursorKind(param) != CXCursor_ParmDecl)
        return b_false;
    CXCursor fn = clang_getCursorSemanticParent(param);
    ArenaTemp t = ScratchGet(&l->arena, 1);
    SigNode *sig = find_sig(l, cx_string(t.arena, clang_getCursorSpelling(fn)));
    ScratchRelease(t);
    SigType *type = sig && !sig->sig.error.size ? sig->sig.type->params : 0;
    for (int i = 0; type && i < clang_Cursor_getNumArguments(fn); i++, type = type->next)
        if (clang_equalCursors(clang_Cursor_getArgument(fn, (unsigned)i), param))
            return matches(l, type, to, b_true);
    return b_false;
}

internal void check_cast(Lint *l, CXCursor c) {
    CXType to = clang_getCursorType(c);
    Children in = children_of(c);
    if (!is_pointer(to) || !in.count || in.count > ArrayCount(in.v))
        return;
    CXCursor what = in.v[in.count - 1]; /* before it: the type's name */
    CXType from = clang_getCursorType(strip(what));
    if (is_zero(what) || is_told(l, what, to))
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
    if (from.kind == CXType_Pointer && clang_getPointeeType(from).kind == CXType_Void && !is_zero(in.v[0]) &&
        !is_told(l, in.v[0], to))
        report(l, c, "pointer-cast", Str8Lit("a void * becomes a pointer to something"));
}

/* a hash map begins with these two, and they say nothing of what is in it */
internal b32 begins_a_map(Lint *l, CXCursor field) {
    ArenaTemp t = ScratchGet(0, 0);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(field));
    String8 of = cx_string(t.arena, clang_getTypeSpelling(clang_getCursorType(clang_getCursorSemanticParent(field))));
    b32 yes = spelled_in_library(l, clang_getCursorLocation(field)) && has_substr(of, Str8Lit("HashMap")) &&
              (Str8Match(name, Str8Lit("arena")) || Str8Match(name, Str8Lit("most")));
    ScratchRelease(t);
    return yes;
}

typedef struct {
    Lint *l;
    b32 names, guarded, value; /* fields are named; a guarded one is; something not zero is given */
} Init;

internal enum CXChildVisitResult look_init(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Init *in = data;
    if (clang_getCursorKind(c) == CXCursor_MemberRef) {
        in->names = b_true;
        CXCursor field = clang_getCursorReferenced(c);
        in->guarded |= is_guarded(in->l, field) && !begins_a_map(in->l, field);
        return CXChildVisit_Continue;
    }
    /* .f = x is one thing with f and x in it */
    Children parts = children_of(c);
    if (clang_getCursorKind(c) == CXCursor_UnexposedExpr && parts.count == 2 &&
        clang_getCursorKind(parts.v[0]) == CXCursor_MemberRef)
        clang_visitChildren(c, look_init, in);
    else if (!is_zero(c))
        in->value = b_true;
    return CXChildVisit_Continue;
}

/* { 0 } is an empty slice; { .r = r } leaves the slice in it empty */
internal void check_init(Lint *l, CXCursor c) {
    if (!is_slice(clang_getCursorType(c)))
        return;
    Init in = { .l = l };
    clang_visitChildren(c, look_init, &in);
    if (in.value && (in.guarded || !in.names))
        report(l, c, "forged-slice", Str8Lit("a slice or string put together by hand; its count may be wrong"));
}

internal enum CXVisitorResult look_pointer(CXCursor field, CXClientData data);

/* is there a pointer in it, however deep? */
internal b32 holds_pointer(CXType t) {
    t = clang_getCanonicalType(t);
    CXType element = clang_getArrayElementType(t);
    if (element.kind != CXType_Invalid)
        return holds_pointer(element);
    if (t.kind != CXType_Record)
        return t.kind == CXType_Pointer;
    b32 yes = b_false;
    clang_Type_visitFields(t, look_pointer, &yes);
    return yes;
}

internal enum CXVisitorResult look_pointer(CXCursor field, CXClientData data) {
    b32 *yes = data;
    *yes |= holds_pointer(clang_getCursorType(field));
    return *yes ? CXVisit_Break : CXVisit_Continue;
}

/* ---- several pointers with one count ----
 * The bounds check goes by the count alone. So all that have it are made at once, or one
 * would have fewer than it says. */

typedef struct {
    Arena *arena;
    String8 count;
    String8 made; /* these are, each between spaces */
    String8List left;
} Sharing;

internal enum CXVisitorResult look_sharing(CXCursor f, CXClientData data) {
    Sharing *s = data;
    String8 name = cx_string(s->arena, clang_getCursorSpelling(f));
    String8 is = Str8Cat3(s->arena, Str8Lit(" "), name, Str8Lit(" "));
    if (Str8Match(count_of(s->arena, f), s->count) && !has_substr(s->made, is))
        Str8ListPush(s->arena, &s->left, Str8Cat3(s->arena, Str8Lit("'"), name, Str8Lit("'")));
    return CXVisit_Continue;
}

/* the fields with the count of `field`, but for those that are made: 'a', 'b' */
internal String8 others_with(Arena *arena, CXCursor field, String8 count, String8 made) {
    Sharing s = { .arena = arena, .count = count, .made = made };
    CXType record = clang_getCursorType(clang_getCursorSemanticParent(field));
    clang_Type_visitFields(clang_getCanonicalType(record), look_sharing, &s);
    return Str8ListJoin(arena, &s.left, Str8Lit(", "));
}

typedef struct {
    CXCursor is; /* p = cbelt_new, in one of the library's macros */
    char const *by;
} MadeBy;

internal enum CXChildVisitResult look_made(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    MadeBy *m = data;
    Children in = children_of(c);
    if (clang_getCursorKind(c) != CXCursor_BinaryOperator || in.count != 2 ||
        clang_getCursorBinaryOperatorKind(c) != CXBinaryOperator_Assign)
        return CXChildVisit_Recurse;
    CXCursor from = strip(in.v[1]);
    if (clang_getCursorKind(from) == CXCursor_MemberRefExpr) /* cbelt_slice.v */
        from = strip(children_of(from).v[0]);
    ArenaTemp t = ScratchGet(0, 0);
    b32 is_it = Str8Match(cx_string(t.arena, clang_getCursorSpelling(from)), Str8C(m->by));
    is_it &= clang_getCursorKind(strip(in.v[0])) == CXCursor_MemberRefExpr;
    ScratchRelease(t);
    if (!is_it)
        return CXChildVisit_Recurse;
    m->is = strip(in.v[0]);
    return CXChildVisit_Break;
}

/* the field one of the library's macros sets in c, by the name of what it sets it to */
internal CXCursor made_in(CXCursor c, char const *by) {
    MadeBy m = { .is = clang_getNullCursor(), .by = by };
    clang_visitChildren(c, look_made, &m);
    return m.is;
}

/* MakeCounted, SetCounted and PushCountedInPlace: only for a pointer that has the count alone */
internal void check_made_alone(Lint *l, CXCursor c) {
    static char const *const by[] = { "cbelt_new", "cbelt_slice", "cbelt_all" };
    CXCursor to = clang_getNullCursor();
    for (u32 i = 0; i < ArrayCount(by) && clang_Cursor_isNull(to); i++)
        to = made_in(c, by[i]);
    if (clang_Cursor_isNull(to))
        return;
    ArenaTemp t = ScratchGet(&l->arena, 1);
    CXCursor field = clang_getCursorReferenced(to);
    String8 count = count_of(t.arena, field);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(field));
    String8 others = count.size
                         ? others_with(t.arena, field, count, Str8Cat3(t.arena, Str8Lit(" "), name, Str8Lit(" ")))
                         : (String8){ 0 };
    if (others.size)
        report(l, c, "forged-slice",
               Str8F(t.arena, "'%.*s' is also the count of %.*s, and they would not have as many: MakeTables",
                     Str8Expand(count), Str8Expand(others)));
    ScratchRelease(t);
}

typedef struct {
    Lint *l;
    Arena *arena;
    CXCursor field; /* one of those made, or null */
    String8 made, count, of;
} Tables;

/* each MakeTable that stands in the block itself. Under an if it may not be reached */
internal enum CXChildVisitResult look_table(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Tables *t = data;
    CXCursor to = clang_getCursorKind(c) == CXCursor_DoStmt ? made_in(c, "cbelt_table") : clang_getNullCursor();
    if (clang_Cursor_isNull(to))
        return CXChildVisit_Continue;
    CXCursor field = clang_getCursorReferenced(to);
    if (!Str8Match(count_of(t->arena, field), t->count) || !Str8Match(Path_Of(t->l, children_of(to).v[0]), t->of)) {
        report(t->l, c, "forged-slice", Str8F(t->arena, "'%.*s' isn't the count of this", Str8Expand(t->count)));
        return CXChildVisit_Continue;
    }
    t->field = field;
    t->made = Str8Cat3(t->arena, t->made, cx_string(t->arena, clang_getCursorSpelling(field)), Str8Lit(" "));
    return CXChildVisit_Continue;
}

typedef struct {
    CXCursor first, last;
} Ends;

internal enum CXChildVisitResult look_ends(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Ends *e = data;
    if (clang_Cursor_isNull(e->first))
        e->first = c;
    e->last = c;
    return CXChildVisit_Continue;
}

/* what a for begins with, and its body */
internal void for_ends(CXCursor c, CXCursor *first, CXCursor *body) {
    Ends e = { clang_getNullCursor(), clang_getNullCursor() };
    clang_visitChildren(c, look_ends, &e);
    *first = e.first;
    *body = e.last;
}

internal enum CXChildVisitResult look_count_set(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    CXCursor *count = data;
    Children in = children_of(c);
    if (clang_getCursorKind(c) == CXCursor_BinaryOperator && in.count == 2 &&
        clang_getCursorBinaryOperatorKind(c) == CXBinaryOperator_Assign && is_zero(in.v[1])) {
        *count = strip(in.v[0]);
        return CXChildVisit_Break;
    }
    return CXChildVisit_Recurse;
}

/* MakeTables(v->nodes, n) { ... }: is each there that has the count? */
internal void check_tables(Lint *l, CXCursor c) {
    ArenaTemp s = ScratchGet(&l->arena, 1);
    CXCursor count = clang_getNullCursor(), body = clang_getNullCursor(), made = clang_getNullCursor();
    clang_visitChildren(c, look_count_set, &count);
    for_ends(c, &made, &body);
    b32 is_tables =
        clang_getCursorKind(made) == CXCursor_DeclStmt &&
        Str8Match(cx_string(s.arena, clang_getCursorSpelling(children_of(made).v[children_of(made).count - 1])),
                  Str8Lit("cbelt_tables"));
    if (is_tables && clang_getCursorKind(count) != CXCursor_MemberRefExpr) {
        report(l, c, "forged-slice", Str8Lit("MakeTables is for the count in a struct"));
    } else if (is_tables) {
        CXCursor field = clang_getCursorReferenced(count);
        Tables t = { .l = l, .arena = s.arena, .field = clang_getNullCursor(), .made = Str8Lit(" ") };
        t.count = cx_string(s.arena, clang_getCursorSpelling(field));
        t.of = Path_Of(l, children_of(count).v[0]);
        if (clang_getCursorKind(body) == CXCursor_CompoundStmt)
            clang_visitChildren(body, look_table, &t);
        else
            look_table(body, c, &t);
        String8 left = others_with(s.arena, field, t.count, t.made);
        if (left.size)
            report(l, c, "forged-slice",
                   Str8F(s.arena, "'%.*s' is also the count of %.*s: make them here, too, each in the block itself",
                         Str8Expand(t.count), Str8Expand(left)));
    }
    ScratchRelease(s);
}

/* PushArrayNoZero, HashSliceMakeNoZero: what was there before is in it. A number
 * may be wrong then; a pointer is one to anywhere */
internal void check_not_zeroed(Lint *l, CXCursor c, CXType made) {
    CXType plain = clang_getCanonicalType(made);
    CXType item = plain.kind == CXType_Pointer ? clang_getPointeeType(plain) : plain;
    if (holds_pointer(item))
        report(l, c, "not-zeroed",
               Str8Lit("this isn't zeroed, and there are pointers in it: they would point anywhere"));
}

/* T of the slice a call makes: of its field v */
internal enum CXVisitorResult look_items(CXCursor field, CXClientData data) {
    CXType *items = data;
    CXType t = clang_getCanonicalType(clang_getCursorType(field));
    if (t.kind == CXType_Pointer)
        *items = t;
    return CXVisit_Continue;
}

internal void look_not_zeroed(Lint *l, CXCursor c, enum CXCursorKind k) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    String8 name = cx_string(t.arena, clang_getCursorSpelling(k == CXCursor_CallExpr ? c : strip(c)));
    if (k == CXCursor_CallExpr && Str8Match(Str8Suffix(name, 10), Str8Lit("MakeNoZero"))) {
        CXType items = { 0 };
        clang_Type_visitFields(clang_getCanonicalType(clang_getCursorType(c)), look_items, &items);
        check_not_zeroed(l, c, items);
    }
    Children in = children_of(c);
    if (k == CXCursor_CStyleCastExpr && in.count && in.count <= ArrayCount(in.v)) {
        String8 made = cx_string(t.arena, clang_getCursorSpelling(strip(in.v[in.count - 1])));
        if (Str8Match(made, Str8Lit("ArenaPushCountNoZero")))
            check_not_zeroed(l, c, clang_getCursorType(c));
    }
    ScratchRelease(t);
}

/* p->n = 0, of a pair in a struct of one's own: CutCounted(p->v, p->n, 0) does the same */
internal b32 empties(Lint *l, CXCursor field, CXCursor value) {
    field = clang_getCursorReferenced(strip(field));
    Children in = children_of(strip(value));
    if (clang_getCursorKind(strip(value)) == CXCursor_BinaryOperator && in.count == 2 &&
        clang_getCursorBinaryOperatorKind(strip(value)) == CXBinaryOperator_Assign)
        return empties(l, field, in.v[1]);
    return is_zero(value) && is_int(clang_getCanonicalType(clang_getCursorType(field))) &&
           !spelled_in_library(l, clang_getCursorLocation(field));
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
        changes = kind == CXCursor_CompoundAssignOperator ||
                  (op == CXBinaryOperator_Assign && !(in.count == 2 && empties(l, in.v[0], in.v[1])));
    }
    /* p - q is a number, and harmless */
    if (steps && is_pointer(clang_getCursorType(c)))
        report(l, c, "pointer-arithmetic", Str8Lit("arithmetic on a pointer; use a slice"));
    else if (changes && is_slice_field(l, in.v[0]))
        report(l, c, "forged-slice", Str8Lit("a field of a slice or string changed by hand; its count may be wrong"));
}

/* ---- walking ---- */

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
    if (k == CXCursor_FunctionDecl && p.file && (p.file->opted || p.file->library))
        check_function(l, c);
    if (k == CXCursor_FunctionDecl && made_by_library(l, c))
        return CXChildVisit_Continue;
    /* p[i] begins where p does, which a macro of the library may have written: PushArray(...)[i] */
    CXSourceLocation written = k == CXCursor_ArraySubscriptExpr ? clang_getRangeEnd(clang_getCursorExtent(c)) : loc;
    if ((k == CXCursor_CallExpr || k == CXCursor_CStyleCastExpr) && p.file && p.file->opted &&
        !is_unsafe(p.file, p.line))
        look_not_zeroed(l, c, k);
    if ((k == CXCursor_DoStmt || k == CXCursor_ForStmt) && p.file && p.file->opted && !is_unsafe(p.file, p.line) &&
        spelled_in_library(l, loc)) {
        if (k == CXCursor_DoStmt)
            check_made_alone(l, c);
        else
            check_tables(l, c);
    }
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

void Lint_Rules(Lint *l) {
    clang_visitChildren(clang_getTranslationUnitCursor(l->tu), check, l);
}
