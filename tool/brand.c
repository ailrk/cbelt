/*
 * The types of expressions, as far as brands go (brand.h).
 *
 * A type is a pointer, a named type with its brands, or plain: something
 * without brands, which C itself checks. A brand is named (commit), fixed
 * (the 'k of the function being checked: some brand, we don't know which) or
 * open (not known yet: the first use says).
 *
 * Regions are not followed yet, only counted (kind.c).
 */
#include "brand.h"
#include "kind.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

typedef enum {
    Brand_Named,
    Brand_Fixed,
    Brand_Open,
} BrandKind;

typedef struct Brand Brand;
struct Brand {
    BrandKind kind;
    String8 name;
    Brand *is; /* Brand_Open: what it turned out to be, or 0 */
};

/* a named type's brands, in the order of its parameters; 0 for a region */
typedef struct BrandList BrandList;
struct BrandList {
    BrandList *next;
    Brand *brand;
};

typedef enum {
    Ty_Plain,
    Ty_Named,
    Ty_Ptr,
    Ty_Open, /* the 'a of `'a ptr` */
} TyKind;

typedef struct Ty Ty;
struct Ty {
    TyKind kind;
    String8 name; /* Ty_Named */
    BrandList *brands;
    Ty *inner;     /* Ty_Ptr; Ty_Open: what it turned out to be, or 0 */
    b32 read_only; /* Ty_Ptr: to const */
};

/* what each 'a stands for in one use of a signature */
typedef struct Binding Binding;
struct Binding {
    Binding *next;
    String8 name;
    Brand *brand;
    Ty *type;
};

typedef struct {
    Binding *first;
    b32 fixed; /* a new 'a is fixed (in the function itself), not open (in a call of it) */
} Bindings;

typedef struct Variable Variable;
struct Variable {
    Variable *next;
    CXCursor decl;
    Ty *type;
};

typedef struct {
    Lint *l;
    Variable *variables;
    String8 function;
    SigNode *sig; /* the function's own */
    Bindings own; /* its 'a */
    Ty *result;
} Checker;

internal Ty g_plain = { .kind = Ty_Plain };

internal Ty *infer(Checker *ck, CXCursor c);
internal void walk(Checker *ck, CXCursor c);

/* ---- making types ---- */

internal Brand *new_brand(Checker *ck, BrandKind kind, String8 name) {
    Brand *b = PushStruct(ck->l->arena, Brand);
    b->kind = kind;
    b->name = name;
    return b;
}

internal Ty *new_type(Checker *ck, TyKind kind) {
    Ty *t = PushStruct(ck->l->arena, Ty);
    t->kind = kind;
    return t;
}

internal Ty *pointer_to(Checker *ck, Ty *inner, b32 read_only) {
    if (inner->kind == Ty_Plain)
        return &g_plain;
    Ty *t = new_type(ck, Ty_Ptr);
    t->inner = inner;
    t->read_only = read_only;
    return t;
}

internal Binding *binding_of(Checker *ck, Bindings *in, String8 name) {
    for (Binding *b = in->first; b; b = b->next)
        if (Str8Match(b->name, name))
            return b;
    Binding *b = PushStruct(ck->l->arena, Binding);
    b->name = name;
    b->brand = new_brand(ck, in->fixed ? Brand_Fixed : Brand_Open, name);
    b->type = in->fixed ? &g_plain : new_type(ck, Ty_Open);
    b->next = in->first;
    in->first = b;
    return b;
}

/* a named type, its brands by the names of its parameters: what CBELT_SLICE
 * makes of Hash shares its 'k */
internal Ty *named_type(Checker *ck, String8 name, Bindings *shared) {
    Ty *t = new_type(ck, Ty_Named);
    t->name = name;
    SigNode *type = Kind_FindType(ck->l, name);
    BrandList **last = &t->brands;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next) {
        BrandList *b = PushStruct(ck->l->arena, BrandList);
        if (!Kind_IsRegion(p))
            b->brand = shared ? binding_of(ck, shared, p->name)->brand : new_brand(ck, Brand_Open, p->name);
        *last = b;
        last = &b->next;
    }
    return t;
}

internal Ty *type_from_c(Checker *ck, CXType c, Bindings *shared) {
    CXType plain = clang_getCanonicalType(c);
    CXType element = clang_getArrayElementType(plain);
    if (plain.kind == CXType_Pointer || element.kind != CXType_Invalid) {
        /* by the type as written, if it is written as one: its typedef's name matters */
        CXType in = plain.kind == CXType_Pointer ? clang_getPointeeType(c) : clang_getArrayElementType(c);
        if (in.kind == CXType_Invalid)
            in = plain.kind == CXType_Pointer ? clang_getPointeeType(plain) : element;
        return pointer_to(ck, type_from_c(ck, in, shared), clang_isConstQualifiedType(in) != 0);
    }
    String8 name = Kind_NameOf(ck->l, c);
    if (plain.kind == CXType_Record || Kind_FindType(ck->l, name))
        return named_type(ck, name, shared);
    return &g_plain;
}

internal Ty *type_from_sig(Checker *ck, SigType *t, Bindings *in) {
    switch (t->kind) {
    case SigType_Const:
    case SigType_Option:
        return type_from_sig(ck, t->inner, in);
    case SigType_Ptr:
        return pointer_to(ck, type_from_sig(ck, t->inner, in), t->inner->kind == SigType_Const);
    case SigType_Var:
        return binding_of(ck, in, t->name)->type;
    case SigType_Fn:
        return &g_plain;
    case SigType_Name:
    case SigType_Arg:
        break;
    }
    SigType *head = t;
    u32 count = 0;
    for (; head->kind == SigType_Arg; head = head->inner)
        count++;
    String8 name = head->name;
    if (Str8HasPrefix(name, Str8Lit("struct ")))
        name = Str8Skip(name, 7);
    Ty *type = named_type(ck, name, 0);
    /* the last argument is outermost */
    for (SigType *arg = t; arg->kind == SigType_Arg; arg = arg->inner) {
        count--;
        BrandList *b = type->brands;
        for (u32 i = 0; i < count && b; i++)
            b = b->next;
        if (!b || !b->brand)
            continue;
        b32 is_var = Str8HasPrefix(arg->name, Str8Lit("'"));
        b->brand = is_var ? binding_of(ck, in, arg->name)->brand : new_brand(ck, Brand_Named, arg->name);
    }
    return type;
}

/* ---- one type going where another is wanted ---- */

internal Brand *known(Brand *b) {
    while (b->kind == Brand_Open && b->is)
        b = b->is;
    return b;
}

internal Ty *known_type(Ty *t) {
    while (t->kind == Ty_Open && t->inner)
        t = t->inner;
    return t;
}

internal b32 is_any(Brand *b) {
    return b->kind == Brand_Named && Str8Match(b->name, Str8Lit("any"));
}

/* copied: it is not written to from the other side, so it may forget its brand */
internal b32 brand_goes(Brand *from, Brand *to, b32 copied) {
    from = known(from);
    to = known(to);
    if (from == to || (copied && is_any(to)))
        return b_true;
    if (to->kind == Brand_Open) {
        to->is = from;
        return b_true;
    }
    if (from->kind == Brand_Open) {
        from->is = to;
        return b_true;
    }
    return from->kind == to->kind && Str8Match(from->name, to->name);
}

internal b32 type_goes(Ty *from, Ty *to, b32 copied) {
    from = known_type(from);
    to = known_type(to);
    if (from == to || from->kind == Ty_Plain || to->kind == Ty_Plain)
        return b_true;
    if (to->kind == Ty_Open) {
        to->inner = from;
        return b_true;
    }
    if (from->kind == Ty_Open) {
        from->inner = to;
        return b_true;
    }
    if (from->kind != to->kind)
        return b_true; /* C has said it already */
    if (from->kind == Ty_Ptr)
        return type_goes(from->inner, to->inner, to->read_only);
    if (!Str8Match(from->name, to->name))
        return b_true;
    b32 ok = b_true;
    BrandList *b = to->brands;
    for (BrandList *a = from->brands; a && b; a = a->next, b = b->next)
        if (a->brand && b->brand)
            ok &= brand_goes(a->brand, b->brand, copied);
    return ok;
}

/* ---- saying ---- */

internal String8 type_shown(Arena *arena, Ty *t) {
    t = known_type(t);
    if (t->kind == Ty_Ptr)
        return Str8Cat2(arena, type_shown(arena, t->inner), t->read_only ? Str8Lit(" const ptr") : Str8Lit(" ptr"));
    String8 s = t->name;
    for (BrandList *b = t->brands; b; b = b->next) {
        if (!b->brand)
            continue;
        Brand *is = known(b->brand);
        String8 name = is->kind == Brand_Open ? Str8Lit("_") : is->name;
        s = Str8Cat3(arena, s, Str8Lit(" "), name);
    }
    return s;
}

internal b32 is_looked_at(Checker *ck, CXCursor c) {
    Place p = place_of(ck->l, clang_getCursorLocation(c));
    return p.file && p.file->opted && !is_unsafe(p.file, p.line);
}

/* `from`, at c, goes where `to` is wanted; what: who wants it. In unsafe
 * code nothing is said, and nothing learned */
internal void goes(Checker *ck, Ty *from, Ty *to, CXCursor c, String8 what) {
    if (!is_looked_at(ck, c))
        return;
    Arena *arena = ck->l->arena;
    String8 have = type_shown(arena, from);
    String8 want = type_shown(arena, to);
    if (!type_goes(from, to, b_true))
        report(ck->l, c, "brand",
               Str8F(arena, "%.*s wants %.*s, and this is %.*s", Str8Expand(what), Str8Expand(want), Str8Expand(have)));
}

/* ---- names ---- */

/* the local's own type, if it is written: FUNCTION.NAME : TYPE */
internal Ty *written_local(Checker *ck, String8 name, CXType c) {
    Ty *type = 0;
    for (SigNode *n = ck->l->sigs; n; n = n->next) {
        b32 is_it = n->sig.kind == Sig_Field && !n->sig.error.size && Str8Match(n->sig.owner, ck->function) &&
                    Str8Match(n->sig.name, name);
        if (!is_it || !matches(ck->l, n->sig.type, c, b_true))
            continue;
        n->bound = b_true;
        type = type_from_sig(ck, n->sig.type, &ck->own);
    }
    return type;
}

internal Ty *variable_type(Checker *ck, CXCursor decl) {
    decl = clang_getCanonicalCursor(decl);
    for (Variable *v = ck->variables; v; v = v->next)
        if (clang_equalCursors(v->decl, decl))
            return v->type;
    CXType c = clang_getCursorType(decl);
    Ty *type = 0;
    if (ck->function.size)
        type = written_local(ck, cx_string(ck->l->arena, clang_getCursorSpelling(decl)), c);
    Variable *v = PushStruct(ck->l->arena, Variable);
    v->decl = decl;
    v->type = type ? type : type_from_c(ck, c, 0);
    v->next = ck->variables;
    ck->variables = v;
    return v->type;
}

/* a field of `base`: as written, the struct's 'a being base's brands */
internal Ty *field_type(Checker *ck, Ty *base, CXCursor field) {
    base = known_type(base);
    if (base->kind == Ty_Ptr)
        base = known_type(base->inner);
    CXCursor record = clang_getCursorSemanticParent(field);
    String8 owner = base->kind == Ty_Named ? base->name : Kind_NameOf(ck->l, clang_getCursorType(record));

    Bindings in = { 0 };
    SigNode *type = Kind_FindType(ck->l, owner);
    BrandList *b = base->kind == Ty_Named ? base->brands : 0;
    for (SigParam *p = type ? type->sig.params : 0; p && b; p = p->next, b = b->next)
        if (b->brand)
            binding_of(ck, &in, p->name)->brand = b->brand;

    SigNode *written = Kind_FindField(ck->l, owner, cx_string(ck->l->arena, clang_getCursorSpelling(field)));
    if (written)
        return type_from_sig(ck, written->sig.type, &in);
    return type_from_c(ck, clang_getCursorType(field), &in);
}

/* ---- expressions ---- */

typedef struct {
    Checker *ck;
    Ty *target;
    String8 owner;
    CXCursor *fields; /* a struct's, for values given in order */
    u32 field_count, at;
} InitWalk;

internal enum CXVisitorResult take_field(CXCursor field, CXClientData data) {
    InitWalk *w = data;
    if (w->fields)
        w->fields[w->field_count] = field;
    w->field_count++;
    return CXVisit_Continue;
}

internal void init_value(Checker *ck, CXCursor c, Ty *target, String8 what);

internal enum CXChildVisitResult look_init_part(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    InitWalk *w = data;
    Checker *ck = w->ck;
    CXCursor field = clang_getNullCursor();
    CXCursor value = c;
    Children parts = children_of(c);
    if (clang_getCursorKind(c) == CXCursor_UnexposedExpr && parts.count == 2 &&
        clang_getCursorKind(parts.v[0]) == CXCursor_MemberRef) {
        field = clang_getCursorReferenced(parts.v[0]); /* .f = x */
        value = parts.v[1];
    } else if (w->fields && w->at < w->field_count) {
        field = w->fields[w->at++];
    }
    if (!clang_Cursor_isNull(field)) {
        String8 name = cx_string(ck->l->arena, clang_getCursorSpelling(field));
        String8 what = Str8F(ck->l->arena, "'%.*s.%.*s'", Str8Expand(w->owner), Str8Expand(name));
        init_value(ck, value, field_type(ck, w->target, field), what);
    } else if (w->target->kind == Ty_Ptr) {
        init_value(ck, value, w->target->inner, Str8Lit("the array")); /* { a, b } */
    } else {
        walk(ck, value);
    }
    return CXChildVisit_Continue;
}

internal void init_list(Checker *ck, CXCursor c, Ty *target) {
    CXType type = clang_getCanonicalType(clang_getCursorType(c));
    InitWalk w = { .ck = ck, .target = known_type(target) };
    if (type.kind == CXType_Record) {
        w.owner = w.target->kind == Ty_Named ? w.target->name : Kind_NameOf(ck->l, clang_getCursorType(c));
        clang_Type_visitFields(type, take_field, &w);
        w.fields = PushArray(ck->l->arena, CXCursor, w.field_count + 1);
        w.field_count = 0;
        clang_Type_visitFields(type, take_field, &w);
    }
    clang_visitChildren(c, look_init_part, &w);
}

internal void init_value(Checker *ck, CXCursor c, Ty *target, String8 what) {
    if (clang_getCursorKind(c) == CXCursor_InitListExpr)
        init_list(ck, c, target);
    else
        goes(ck, infer(ck, c), target, c, what);
}

internal String8 argument_said(Checker *ck, String8 function, u32 number) {
    return Str8F(ck->l->arena, "argument %u of '%.*s'", number, Str8Expand(function));
}

internal Ty *infer_call(Checker *ck, CXCursor c) {
    CXCursor fn = clang_getCursorReferenced(c);
    int count = clang_Cursor_getNumArguments(c);
    b32 is_function = clang_getCursorKind(fn) == CXCursor_FunctionDecl;
    String8 name = is_function ? cx_string(ck->l->arena, clang_getCursorSpelling(fn)) : (String8){ 0 };
    SigNode *sig = is_function ? find_sig(ck->l, name) : 0;
    Bindings in = { 0 };

    if (sig && !sig->sig.error.size) {
        SigType *param = sig->sig.type->params;
        for (int i = 0; i < count; i++) {
            CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
            Ty *have = infer(ck, arg);
            if (param) {
                goes(ck, have, type_from_sig(ck, param, &in), arg, argument_said(ck, name, (u32)i + 1));
                param = param->next;
            }
        }
        return type_from_sig(ck, sig->sig.type->inner, &in);
    }
    /* what CBELT_SLICE makes: each 'k in its types is the same one */
    b32 made = is_function && made_by_library(ck->l, fn);
    CXType type = clang_getCursorType(fn);
    for (int i = 0; i < count; i++) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        Ty *have = infer(ck, arg);
        if (made && i < clang_getNumArgTypes(type)) {
            Ty *want = type_from_c(ck, clang_getArgType(type, (unsigned)i), &in);
            goes(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
        }
    }
    return type_from_c(ck, clang_getCursorType(c), made ? &in : 0);
}

internal Ty *infer_operator(Checker *ck, CXCursor c) {
    Children in = children_of(c);
    if (in.count != 2)
        return &g_plain;
    Ty *left = infer(ck, in.v[0]);
    Ty *right = infer(ck, in.v[1]);
    switch (clang_getCursorBinaryOperatorKind(c)) {
    case CXBinaryOperator_Assign:
        goes(ck, right, left, in.v[1], Str8Lit("the place it is put in"));
        return left;
    case CXBinaryOperator_Comma:
        return right;
    case CXBinaryOperator_Add:
    case CXBinaryOperator_Sub:
    case CXBinaryOperator_AddAssign:
    case CXBinaryOperator_SubAssign:
        return is_pointer(clang_getCursorType(c)) ? (left->kind == Ty_Plain ? right : left) : &g_plain;
    default:
        return &g_plain;
    }
}

/* c ? a : b, where a and b differ: some brand, no longer known which */
internal Ty *either(Checker *ck, Ty *a, Ty *b) {
    a = known_type(a);
    b = known_type(b);
    if (a->kind != Ty_Named || b->kind != Ty_Named || !Str8Match(a->name, b->name)) {
        type_goes(a, b, b_false);
        return a->kind == Ty_Plain ? b : a;
    }
    Ty *t = new_type(ck, Ty_Named);
    t->name = a->name;
    BrandList **last = &t->brands;
    BrandList *y = b->brands;
    for (BrandList *x = a->brands; x && y; x = x->next, y = y->next) {
        BrandList *one = PushStruct(ck->l->arena, BrandList);
        if (x->brand && y->brand)
            one->brand =
                brand_goes(x->brand, y->brand, b_false) ? x->brand : new_brand(ck, Brand_Named, Str8Lit("any"));
        *last = one;
        last = &one->next;
    }
    return t;
}

internal enum CXChildVisitResult walk_child(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    walk(data, c);
    return CXChildVisit_Continue;
}

internal Ty *infer_unary(Checker *ck, CXCursor c, CXCursor of) {
    Ty *t = known_type(infer(ck, of));
    switch (clang_getCursorUnaryOperatorKind(c)) {
    case CXUnaryOperator_AddrOf:
        return pointer_to(ck, t, b_false);
    case CXUnaryOperator_Deref:
        return t->kind == Ty_Ptr ? t->inner : &g_plain;
    case CXUnaryOperator_PostInc:
    case CXUnaryOperator_PostDec:
    case CXUnaryOperator_PreInc:
    case CXUnaryOperator_PreDec:
    case CXUnaryOperator_Extension:
        return t;
    default:
        return &g_plain;
    }
}

internal Ty *infer(Checker *ck, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    CXType type = clang_getCursorType(c);
    Children in = children_of(c);
    if (k == CXCursor_CallExpr)
        return infer_call(ck, c);
    if (k == CXCursor_DeclRefExpr) {
        CXCursor to = clang_getCursorReferenced(c);
        enum CXCursorKind what = clang_getCursorKind(to);
        return what == CXCursor_VarDecl || what == CXCursor_ParmDecl ? variable_type(ck, to) : &g_plain;
    }
    if (k == CXCursor_MemberRefExpr && in.count)
        return field_type(ck, infer(ck, in.v[0]), clang_getCursorReferenced(c));
    if ((k == CXCursor_ParenExpr || k == CXCursor_UnexposedExpr) && in.count == 1) {
        Ty *t = infer(ck, in.v[0]);
        return t->kind == Ty_Plain ? type_from_c(ck, type, 0) : t;
    }
    if (k == CXCursor_ArraySubscriptExpr && in.count == 2) {
        Ty *base = known_type(infer(ck, in.v[0]));
        Ty *index = known_type(infer(ck, in.v[1]));
        Ty *array = base->kind == Ty_Ptr ? base : index;
        return array->kind == Ty_Ptr ? array->inner : &g_plain;
    }
    if (k == CXCursor_UnaryOperator && in.count == 1)
        return infer_unary(ck, c, in.v[0]);
    if (k == CXCursor_BinaryOperator || k == CXCursor_CompoundAssignOperator)
        return infer_operator(ck, c);
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        walk(ck, in.v[0]);
        Ty *yes = infer(ck, in.v[1]);
        Ty *no = infer(ck, in.v[2]);
        return either(ck, yes, no);
    }
    if (k == CXCursor_InitListExpr) {
        Ty *t = type_from_c(ck, type, 0);
        init_list(ck, c, t);
        return t;
    }
    if (k == CXCursor_CompoundLiteralExpr && in.count && in.count <= ArrayCount(in.v))
        return infer(ck, in.v[in.count - 1]);
    clang_visitChildren(c, walk_child, ck);
    return type_from_c(ck, type, 0);
}

/* ---- statements ---- */

internal void walk(Checker *ck, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k == CXCursor_VarDecl) {
        Ty *type = variable_type(ck, c);
        CXCursor value = clang_Cursor_getVarDeclInitializer(c);
        if (!clang_Cursor_isNull(value)) {
            String8 name = cx_string(ck->l->arena, clang_getCursorSpelling(c));
            init_value(ck, value, type, Str8F(ck->l->arena, "'%.*s'", Str8Expand(name)));
        }
        return;
    }
    if (k == CXCursor_ReturnStmt) {
        Children in = children_of(c);
        if (in.count == 1)
            goes(ck, infer(ck, in.v[0]), ck->result, in.v[0],
                 Str8F(ck->l->arena, "the result of '%.*s'", Str8Expand(ck->function)));
        return;
    }
    if (clang_isExpression(k))
        infer(ck, c);
    else
        clang_visitChildren(c, walk_child, ck);
}

internal void check_function_body(Checker *ck, CXCursor fn) {
    ck->function = cx_string(ck->l->arena, clang_getCursorSpelling(fn));
    ck->sig = find_sig(ck->l, ck->function);
    ck->own = (Bindings){ .fixed = b_true };
    ck->result = &g_plain;
    if (ck->sig && !ck->sig->sig.error.size) {
        SigType *param = ck->sig->sig.type->params;
        int count = clang_Cursor_getNumArguments(fn);
        for (int i = 0; i < count && param; i++, param = param->next) {
            Variable *v = PushStruct(ck->l->arena, Variable);
            v->decl = clang_getCanonicalCursor(clang_Cursor_getArgument(fn, (unsigned)i));
            v->type = type_from_sig(ck, param, &ck->own);
            v->next = ck->variables;
            ck->variables = v;
        }
        ck->result = type_from_sig(ck, ck->sig->sig.type->inner, &ck->own);
    }
    clang_visitChildren(fn, walk_child, ck);
    ck->function = (String8){ 0 };
}

internal enum CXChildVisitResult look_top(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Checker *ck = data;
    enum CXCursorKind k = clang_getCursorKind(c);
    Place p = place_of(ck->l, clang_getCursorLocation(c));
    if (!p.file || !p.file->opted)
        return CXChildVisit_Continue;
    if (k == CXCursor_VarDecl)
        walk(ck, c);
    else if (k == CXCursor_FunctionDecl && clang_isCursorDefinition(c) && !made_by_library(ck->l, c))
        check_function_body(ck, c);
    return CXChildVisit_Continue;
}

void Brand_Check(Lint *l) {
    Checker ck = { .l = l, .result = &g_plain };
    clang_visitChildren(clang_getTranslationUnitCursor(l->tu), look_top, &ck);
}
