/*
 * The types of expressions, as far as brands and newtypes go (brand.h).
 * What goes where is said to the solver (solve.h), which decides at the end.
 *
 * Regions are not followed yet, only counted (kind.c).
 */
#include "brand.h"
#include "kind.h"
#include "solve.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

/* what each 'a stands for in one use of a signature */
typedef struct Binding Binding;
struct Binding {
    Binding *next;
    String8 name;
    Brand *brand;
    Ty *type;
    Region *region;
};

/* 'k : object, in a call: what 'k turns out to be is an object */
typedef struct Bound Bound;
struct Bound {
    Bound *next;
    Brand *brand;
    String8 group;
};

/* the region of a pointer or a type that nothing is written of */
typedef enum {
    Unsaid_Open,   /* what goes in says */
    Unsaid_Param,  /* somewhere that outlives the function, a parameter's */
    Unsaid_Static, /* a global's */
    Unsaid_Shared, /* the same all through: what CBELT_SLICE makes has one 'r */
} UnsaidRegion;

/* a 'r that is only in a function's result */
typedef enum {
    ResultRegion_None, /* these are the parameters */
    ResultRegion_New,  /* the result is own: a new scope */
    ResultRegion_Static,
} ResultRegion;

typedef struct {
    Binding *first;
    UnsaidRegion unsaid;
    String8 shared_name; /* Unsaid_Shared: the 'r it is */
    ResultRegion result;
    CXCursor at; /* the call */
    Bound *bounds;
    b32 fixed; /* a new 'a is fixed (in the function itself), not open (in a call of it) */
} Bindings;

typedef struct {
    Lint *l;
    Solver solver; /* of the whole unit: a global's brand is one for all functions */
    Variable *variables;
    String8 function;
    SigNode *sig; /* the function's own */
    Bindings own; /* its 'a */
    Ty *result;
    Origin *stack; /* the function's variables */
    u32 scope_count;
    ArenaUse *uses;
    b32 quiet; /* looked at a second time: nothing is said */
} Checker;

internal Ty g_plain = { .kind = Ty_Plain };
internal Origin g_static = { .kind = Origin_Static };

internal Ty *infer(Checker *ck, CXCursor c);
internal void walk(Checker *ck, CXCursor c);

/* ---- making types ---- */

internal Ty *new_type(Checker *ck, TyKind kind) {
    Ty *t = PushStruct(ck->l->arena, Ty);
    t->kind = kind;
    return t;
}

internal Ty *pointer_to(Checker *ck, Ty *inner, b32 read_only) {
    Ty *t = new_type(ck, Ty_Ptr);
    t->inner = inner;
    t->region = Region_New(ck->l->arena);
    t->read_only = read_only;
    return t;
}

/* ---- regions ---- */

internal Origin *new_origin(Checker *ck, OriginKind kind, String8 name) {
    Origin *o = PushStruct(ck->l->arena, Origin);
    o->kind = kind;
    o->name = name;
    return o;
}

internal Region *static_region(Checker *ck) {
    return Region_Of(ck->l->arena, &g_static);
}

internal Region *new_scope(Checker *ck, CXCursor call) {
    Origin *o = new_origin(ck, Origin_Scope, Str8Lit(""));
    o->line = place_of(ck->l, clang_getCursorLocation(call)).line;
    o->order = ++ck->scope_count;
    return Region_Of(ck->l->arena, o);
}

/* what a new 'r stands for */
internal Region *new_region(Checker *ck, Bindings *in, String8 name) {
    b32 in_call = !in->fixed;
    if (in->result == ResultRegion_Static)
        return static_region(ck);
    if (in->result == ResultRegion_New && in_call)
        return new_scope(ck, in->at);
    if (in->result == ResultRegion_New || in_call)
        return Region_New(ck->l->arena);
    return Region_Of(ck->l->arena, new_origin(ck, Origin_Param, name));
}

internal Binding *binding_of(Checker *ck, Bindings *in, String8 name) {
    for (Binding *b = in->first; b; b = b->next)
        if (Str8Match(b->name, name))
            return b;
    Binding *b = PushStruct(ck->l->arena, Binding);
    b->name = name;
    b->brand = Solve_NewBrand(&ck->solver, in->fixed ? Brand_Fixed : Brand_Open, name);
    b->brand->strict = !in->fixed;
    b->type = in->fixed ? &g_plain : new_type(ck, Ty_Open);
    b->region = new_region(ck, in, name);
    b->next = in->first;
    in->first = b;
    return b;
}

internal Region *unsaid_region(Checker *ck, Bindings *in) {
    switch (in ? in->unsaid : Unsaid_Open) {
    case Unsaid_Param:
        return Region_Of(ck->l->arena, new_origin(ck, Origin_Param, Str8Lit("a place not said")));
    case Unsaid_Static:
        return static_region(ck);
    case Unsaid_Shared:
        return binding_of(ck, in, in->shared_name)->region;
    case Unsaid_Open:
        break;
    }
    return Region_New(ck->l->arena);
}

/* a named type, its brands by the names of its parameters: what CBELT_SLICE
 * makes of Hash shares its 'k */
internal Ty *named_type(Checker *ck, String8 name, Bindings *in) {
    Ty *t = Solve_NewNamed(&ck->solver, name);
    b32 shares = in && in->unsaid == Unsaid_Shared;
    for (BrandList *b = t->brands; b; b = b->next) {
        if (b->region)
            b->region = unsaid_region(ck, in);
        else if (shares)
            b->brand = binding_of(ck, in, b->brand->name)->brand;
    }
    return t;
}

/* a named type, or the number a newtype is */
internal Ty *type_of_name(Checker *ck, String8 name, Bindings *in) {
    Ty *t = named_type(ck, name, in);
    b32 is_number = Kind_IsNumber(Kind_FindType(ck->l, name));
    return is_number ? Solve_NewNumber(&ck->solver, Number_New, t) : t;
}

internal Ty *type_from_c(Checker *ck, CXType c, Bindings *in) {
    CXType plain = clang_getCanonicalType(c);
    CXType element = clang_getArrayElementType(plain);
    if (plain.kind == CXType_Pointer || element.kind != CXType_Invalid) {
        /* by the type as written, if it is written as one: its typedef's name matters */
        CXType to = plain.kind == CXType_Pointer ? clang_getPointeeType(c) : clang_getArrayElementType(c);
        if (to.kind == CXType_Invalid)
            to = plain.kind == CXType_Pointer ? clang_getPointeeType(plain) : element;
        Ty *t = pointer_to(ck, type_from_c(ck, to, in), clang_isConstQualifiedType(to) != 0);
        t->region = unsaid_region(ck, in);
        return t;
    }
    String8 name = Kind_NameOf(ck->l, c);
    if (plain.kind == CXType_Record || Kind_FindType(ck->l, name))
        return type_of_name(ck, name, in);
    if (is_int(plain))
        return Solve_NewNumber(&ck->solver, Number_Plain, 0);
    return &g_plain;
}

/* u32 and the like, but for a newtype */
internal b32 is_c_number(Checker *ck, String8 name) {
    if (Kind_FindType(ck->l, name))
        return b_false;
    for (NamedType *t = ck->l->types; t; t = t->next)
        if (Str8Match(t->name, name))
            return is_int(clang_getCanonicalType(t->type));
    return b_false;
}

internal Bound *bound_before(Checker *ck, Bound *rest, Brand *brand, String8 group) {
    Bound *b = PushStruct(ck->l->arena, Bound);
    b->next = rest;
    b->brand = brand;
    b->group = group;
    return b;
}

internal Brand *brand_from_arg(Checker *ck, SigType *arg, Bindings *in) {
    if (!Str8HasPrefix(arg->name, Str8Lit("'")))
        return Solve_NewBrand(&ck->solver, Brand_Named, arg->name);
    Brand *brand = binding_of(ck, in, arg->name)->brand;
    if (!arg->bound.size)
        return brand;
    if (brand->kind == Brand_Fixed) {
        brand->bound = arg->bound;
        return brand;
    }
    /* in a call: a brand of its own, that must be under the bound */
    in->bounds = bound_before(ck, in->bounds, brand, arg->bound);
    return brand;
}

internal Region *region_from_arg(Checker *ck, String8 name, Bindings *in) {
    if (Str8Match(name, Str8Lit("static")))
        return static_region(ck);
    return binding_of(ck, in, name)->region;
}

internal Ty *type_from_sig(Checker *ck, SigType *t, Bindings *in) {
    switch (t->kind) {
    case SigType_Const:
    case SigType_Option:
        return type_from_sig(ck, t->inner, in);
    case SigType_Ptr: {
        Ty *p = pointer_to(ck, type_from_sig(ck, t->inner, in), t->inner->kind == SigType_Const);
        p->region = unsaid_region(ck, in);
        return p;
    }
    case SigType_Var:
        return binding_of(ck, in, t->name)->type;
    case SigType_Fn:
        return &g_plain;
    case SigType_Name:
    case SigType_Arg:
        break;
    }
    if (t->kind == SigType_Arg && t->inner->kind == SigType_Ptr) { /* T ptr 'r */
        Ty *p = type_from_sig(ck, t->inner, in);
        p->region = region_from_arg(ck, t->name, in);
        return p;
    }
    SigType *head = t;
    u32 count = 0;
    for (; head->kind == SigType_Arg; head = head->inner)
        count++;
    String8 name = head->name;
    if (Str8HasPrefix(name, Str8Lit("struct ")))
        name = Str8Skip(name, 7);
    Ty *whole = type_of_name(ck, name, 0); /* its regions and brands follow */
    Ty *type = whole->kind == Ty_Number ? whole->number->is : whole;
    if (is_c_number(ck, name))
        return Solve_NewNumber(&ck->solver, Number_Plain, 0);
    /* the last argument is outermost */
    for (SigType *arg = t; arg->kind == SigType_Arg; arg = arg->inner) {
        count--;
        BrandList *b = type->brands;
        for (u32 i = 0; i < count && b; i++)
            b = b->next;
        if (b && b->region)
            b->region = region_from_arg(ck, arg->name, in);
        else if (b)
            b->brand = brand_from_arg(ck, arg, in);
    }
    return whole;
}

/* ---- saying what goes where ---- */

internal b32 is_looked_at(Checker *ck, CXCursor c) {
    Place p = place_of(ck->l, clang_getCursorLocation(c));
    return !ck->quiet && p.file && p.file->opted && !is_unsafe(p.file, p.line);
}

/* `from`, at c, goes where `to` is wanted; what: who wants it. In unsafe
 * code nothing is said, and nothing learned */
internal void goes(Checker *ck, Ty *from, Ty *to, CXCursor c, String8 what) {
    if (is_looked_at(ck, c))
        Solve_Say(&ck->solver, from, to, Relation_Goes, c, what);
}

/* ---- names ---- */

/* the local's own type, if it is written: FUNCTION.NAME : TYPE */
internal Ty *written_local(Checker *ck, String8 name, CXType c) {
    /* the function's 'a are what they are; another one is worked out */
    Bindings in = { .first = ck->own.first };
    Ty *type = 0;
    for (SigNode *n = ck->l->sigs; n; n = n->next) {
        b32 is_it = n->sig.kind == Sig_Field && !n->sig.error.size && Str8Match(n->sig.owner, ck->function) &&
                    Str8Match(n->sig.name, name);
        if (!is_it || !matches(ck->l, n->sig.type, c, b_true))
            continue;
        n->bound = b_true;
        type = type_from_sig(ck, n->sig.type, &in);
    }
    return type;
}

/* a local's number is what is put in it: u32 at = Idx_Find(...) */
internal Ty *local_type(Checker *ck, CXType c) {
    Ty *t = type_from_c(ck, c, 0);
    CXType element = clang_getArrayElementType(clang_getCanonicalType(c));
    if (t->kind == Ty_Number && t->number->state == Number_Plain)
        return Solve_OpenNumber(&ck->solver);
    if (t->kind != Ty_Ptr)
        return t;
    if (t->inner->kind == Ty_Number && t->inner->number->state == Number_Plain)
        t->inner = Solve_OpenNumber(&ck->solver);
    if (element.kind != CXType_Invalid)
        t->region = Region_Of(ck->l->arena, ck->stack); /* an array is there itself */
    return t;
}

/* a function's own, and gone when it returns */
internal b32 is_on_stack(CXCursor decl) {
    b32 in_function = clang_getCursorKind(clang_getCursorSemanticParent(decl)) == CXCursor_FunctionDecl;
    b32 is_param = clang_getCursorKind(decl) == CXCursor_ParmDecl;
    return is_param || (in_function && clang_Cursor_getStorageClass(decl) != CX_SC_Static);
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
    Bindings lasts = { .unsaid = Unsaid_Static };
    b32 is_own = is_on_stack(decl) && ck->stack;
    v->type = type ? type : is_own ? local_type(ck, c) : type_from_c(ck, c, &lasts);
    v->next = ck->variables;
    ck->variables = v;
    return v->type;
}

/* a field of `base`: as written, the struct's 'a being base's brands */
internal Ty *field_type(Checker *ck, Ty *base, CXCursor field) {
    base = Solve_Known(base);
    if (base->kind == Ty_Ptr)
        base = Solve_Known(base->inner);
    CXCursor record = clang_getCursorSemanticParent(field);
    String8 owner = base->kind == Ty_Named ? base->name : Kind_NameOf(ck->l, clang_getCursorType(record));

    Bindings in = { 0 };
    SigNode *type = Kind_FindType(ck->l, owner);
    BrandList *b = base->kind == Ty_Named ? base->brands : 0;
    for (SigParam *p = type ? type->sig.params : 0; p && b; p = p->next, b = b->next) {
        Binding *is = binding_of(ck, &in, p->name);
        if (b->region)
            is->region = b->region;
        else
            is->brand = b->brand;
    }

    SigNode *written = Kind_FindField(ck->l, owner, cx_string(ck->l->arena, clang_getCursorSpelling(field)));
    if (written)
        return type_from_sig(ck, written->sig.type, &in);
    /* what CBELT_SLICE makes: v points into the slice's 'r. Else nothing is known */
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        if (Kind_IsRegion(p) && !in.shared_name.size)
            in.shared_name = p->name;
    in.unsaid = in.shared_name.size ? Unsaid_Shared : Unsaid_Open;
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
    InitWalk w = { .ck = ck, .target = Solve_Known(target) };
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

/* Hash ('k : object): what 'k is here goes where an object is wanted, too */
internal void keep_bounds(Checker *ck, Bindings *in, Ty *want, CXCursor at, String8 what) {
    for (Bound *b = in->bounds; b; b = b->next) {
        Ty *named = want;
        while (named->kind == Ty_Ptr)
            named = Solve_Known(named->inner);
        if (named->kind == Ty_Number)
            named = named->number->is;
        BrandList *have_brand = PushStruct(ck->l->arena, BrandList);
        BrandList *want_brand = PushStruct(ck->l->arena, BrandList);
        have_brand->brand = b->brand;
        want_brand->brand = Solve_NewBrand(&ck->solver, Brand_Named, b->group);
        Ty *have = new_type(ck, Ty_Named);
        Ty *bound = new_type(ck, Ty_Named);
        have->name = named->name;
        have->brands = have_brand;
        bound->name = named->name;
        bound->brands = want_brand;
        goes(ck, have, bound, at, what);
    }
}

/* an arena handed to a call: something is made there while other scopes may be open (own.c) */
internal void note_arena(Checker *ck, Ty *have, Ty *want, CXCursor arg) {
    have = Solve_Known(have);
    Ty *in_have = have->kind == Ty_Ptr ? Solve_Known(have->inner) : have;
    Ty *in_want = want->kind == Ty_Ptr ? Solve_Known(want->inner) : want;
    b32 makes = in_want->kind == Ty_Named && in_want->brands && in_want->brands->makes;
    if (!makes || in_have->kind != Ty_Named || !in_have->brands || !is_looked_at(ck, arg))
        return;
    ArenaUse *use = PushStruct(ck->l->arena, ArenaUse);
    use->arg = arg;
    use->region = in_have->brands->region;
    use->next = ck->uses;
    ck->uses = use;
}

/* where 's != 'c, 's = scratch, 'r != scratch */
internal void keep_where(Checker *ck, SigNode *sig, Bindings *in, CXCursor call, String8 name) {
    for (SigWhere *w = sig->sig.where; w; w = w->next) {
        Region *left = Region_Known(binding_of(ck, in, w->left)->region);
        if (w->kind == Where_Scratch && left->is)
            left->is->scratch = b_true;
        if (w->kind == Where_Apart && left->is)
            left->is->apart = binding_of(ck, in, w->right)->region;
        if (w->kind == Where_NotScratch && is_looked_at(ck, call))
            Solve_NoScratch(&ck->solver, left, call,
                            Str8F(ck->l->arena, "%.*s of '%.*s'", Str8Expand(w->left), Str8Expand(name)));
    }
}

internal Ty *infer_call(Checker *ck, CXCursor c) {
    CXCursor fn = clang_getCursorReferenced(c);
    int count = clang_Cursor_getNumArguments(c);
    b32 is_function = clang_getCursorKind(fn) == CXCursor_FunctionDecl;
    String8 name = is_function ? cx_string(ck->l->arena, clang_getCursorSpelling(fn)) : (String8){ 0 };
    SigNode *sig = is_function ? find_sig(ck->l, name) : 0;
    Bindings in = { .at = c };

    if (sig && !sig->sig.error.size) {
        SigType *param = sig->sig.type->params;
        for (int i = 0; i < count; i++) {
            CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
            Ty *have = infer(ck, arg);
            if (param) {
                in.bounds = 0;
                Ty *want = type_from_sig(ck, param, &in);
                goes(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
                keep_bounds(ck, &in, want, arg, argument_said(ck, name, (u32)i + 1));
                note_arena(ck, have, want, arg);
                param = param->next;
            }
        }
        SigType *result = sig->sig.type->inner;
        in.result = result->own ? ResultRegion_New : ResultRegion_Static;
        Ty *type = type_from_sig(ck, result, &in);
        keep_where(ck, sig, &in, c, name);
        return type;
    }
    /* what CBELT_SLICE makes: each 'k in its types is the same one, and so is where it lives */
    b32 made = is_function && made_by_library(ck->l, fn);
    if (made) {
        in.unsaid = Unsaid_Shared;
        in.shared_name = Str8Lit("'r");
    }
    CXType type = clang_getCursorType(fn);
    for (int i = 0; i < count; i++) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        Ty *have = infer(ck, arg);
        if (made && i < clang_getNumArgTypes(type)) {
            Ty *want = type_from_c(ck, clang_getArgType(type, (unsigned)i), &in);
            if (want->kind == Ty_Ptr)
                want->region = Region_New(ck->l->arena); /* the array itself may be anywhere */
            goes(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
            note_arena(ck, have, want, arg);
        }
    }
    return type_from_c(ck, clang_getCursorType(c), made ? &in : 0);
}

internal Ty *as_number(Checker *ck, Ty *t) {
    t = Solve_Known(t);
    return t->kind == Ty_Number ? t : Solve_NewNumber(&ck->solver, Number_Plain, 0);
}

internal void compare(Checker *ck, Ty *a, Ty *b, CXCursor at) {
    if (is_looked_at(ck, at))
        Solve_Say(&ck->solver, a, b, Relation_Compared, at, Str8Lit(""));
}

/* the result of a number's + and -, and what is wrong with it is told at `at` */
internal Ty *arithmetic(Checker *ck, NumberOpKind op, Ty *a, Ty *b, CXCursor at) {
    if (!is_looked_at(ck, at))
        return Solve_OpenNumber(&ck->solver);
    return Solve_Operator(&ck->solver, op, as_number(ck, a), as_number(ck, b), at);
}

internal Ty *infer_operator(Checker *ck, CXCursor c) {
    Children in = children_of(c);
    if (in.count != 2)
        return &g_plain;
    Ty *left = infer(ck, in.v[0]);
    Ty *right = infer(ck, in.v[1]);
    b32 on_pointer = is_pointer(clang_getCursorType(c));
    b32 on_number = is_int(clang_getCanonicalType(clang_getCursorType(c)));
    enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(c);
    b32 is_add = op == CXBinaryOperator_Add || op == CXBinaryOperator_AddAssign;
    b32 is_sub = op == CXBinaryOperator_Sub || op == CXBinaryOperator_SubAssign;
    if (op == CXBinaryOperator_Assign) {
        goes(ck, right, left, in.v[1], Str8Lit("the place it is put in"));
        return left;
    }
    if (op == CXBinaryOperator_Comma)
        return right;
    if (on_pointer)
        return left->kind == Ty_Ptr ? left : right;
    if (op >= CXBinaryOperator_LT && op <= CXBinaryOperator_NE) {
        compare(ck, left, right, in.v[1]);
        return Solve_NewNumber(&ck->solver, Number_Plain, 0);
    }
    if (!on_number)
        return &g_plain;
    NumberOpKind kind = is_add ? NumberOp_Add : is_sub ? NumberOp_Sub : NumberOp_Other;
    Ty *result = arithmetic(ck, kind, left, right, in.v[1]);
    if (clang_getCursorKind(c) == CXCursor_CompoundAssignOperator) {
        goes(ck, result, left, in.v[1], Str8Lit("the place it is put in"));
        return left;
    }
    return result;
}

/* c ? a : b: something that either goes into */
internal Ty *either(Checker *ck, CXCursor at, Ty *a, Ty *b) {
    a = Solve_Known(a);
    b = Solve_Known(b);
    if (a->kind == Ty_Plain || a->kind != b->kind)
        return a->kind == Ty_Plain ? b : a;
    b32 same_name = a->kind == Ty_Named && Str8Match(a->name, b->name);
    if (a->kind != Ty_Number && !same_name)
        return a;
    Ty *t = a->kind == Ty_Number ? Solve_OpenNumber(&ck->solver) : Solve_NewNamed(&ck->solver, a->name);
    goes(ck, a, t, at, Str8Lit("this"));
    goes(ck, b, t, at, Str8Lit("this"));
    return t;
}

internal enum CXChildVisitResult walk_child(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    walk(data, c);
    return CXChildVisit_Continue;
}

/* where the thing itself is, of which c is the name: for &c */
internal Region *place_region(Checker *ck, CXCursor c) {
    c = strip(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_DeclRefExpr) {
        CXCursor to = clang_getCursorReferenced(c);
        return is_on_stack(to) && ck->stack ? Region_Of(ck->l->arena, ck->stack) : static_region(ck);
    }
    b32 through = k == CXCursor_ArraySubscriptExpr || k == CXCursor_UnaryOperator ||
                  (k == CXCursor_MemberRefExpr && in.count && is_pointer(clang_getCursorType(in.v[0])));
    if (k == CXCursor_MemberRefExpr && in.count && !through)
        return place_region(ck, in.v[0]);
    if (!through || !in.count)
        return Region_New(ck->l->arena);
    b32 was_quiet = ck->quiet;
    ck->quiet = b_true;
    Ty *t = Solve_Known(infer(ck, in.v[0]));
    ck->quiet = was_quiet;
    return t->kind == Ty_Ptr ? t->region : Region_New(ck->l->arena);
}

internal Ty *infer_address(Checker *ck, Ty *t, CXCursor of) {
    Ty *p = pointer_to(ck, t, b_false);
    p->region = place_region(ck, of);
    return p;
}

internal Ty *infer_unary(Checker *ck, CXCursor c, CXCursor of) {
    Ty *t = Solve_Known(infer(ck, of));
    switch (clang_getCursorUnaryOperatorKind(c)) {
    case CXUnaryOperator_AddrOf:
        return infer_address(ck, t, of);
    case CXUnaryOperator_Deref:
        return t->kind == Ty_Ptr ? t->inner : &g_plain;
    case CXUnaryOperator_PostInc:
    case CXUnaryOperator_PostDec:
    case CXUnaryOperator_PreInc:
    case CXUnaryOperator_PreDec:
    case CXUnaryOperator_Extension:
        return t;
    case CXUnaryOperator_Minus:
    case CXUnaryOperator_Not:
        return t->kind == Ty_Number ? arithmetic(ck, NumberOp_Other, t, t, of) : t;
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
    if (k == CXCursor_IntegerLiteral || k == CXCursor_CharacterLiteral)
        return Solve_OpenNumber(&ck->solver); /* a constant may be any number */
    if (k == CXCursor_DeclRefExpr) {
        CXCursor to = clang_getCursorReferenced(c);
        enum CXCursorKind what = clang_getCursorKind(to);
        if (what == CXCursor_EnumConstantDecl)
            return Solve_OpenNumber(&ck->solver);
        return what == CXCursor_VarDecl || what == CXCursor_ParmDecl ? variable_type(ck, to) : &g_plain;
    }
    if (k == CXCursor_StringLiteral) {
        Bindings lasts = { .unsaid = Unsaid_Static };
        return type_from_c(ck, type, &lasts);
    }
    if (k == CXCursor_MemberRefExpr && in.count) {
        Ty *t = field_type(ck, infer(ck, in.v[0]), clang_getCursorReferenced(c));
        b32 is_array = clang_getArrayElementType(clang_getCanonicalType(type)).kind != CXType_Invalid;
        if (is_array && t->kind == Ty_Ptr)
            t->region = place_region(ck, c);
        return t;
    }
    if ((k == CXCursor_ParenExpr || k == CXCursor_UnexposedExpr) && in.count == 1) {
        Ty *t = infer(ck, in.v[0]);
        return t->kind == Ty_Plain ? type_from_c(ck, type, 0) : t;
    }
    if (k == CXCursor_ArraySubscriptExpr && in.count == 2) {
        Ty *base = Solve_Known(infer(ck, in.v[0]));
        Ty *index = Solve_Known(infer(ck, in.v[1]));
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
        return either(ck, c, yes, no);
    }
    if (k == CXCursor_CStyleCastExpr && in.count && in.count <= ArrayCount(in.v)) {
        /* (u64)n is still what n is, and a cast to a pointer says nothing of it */
        Ty *t = Solve_Known(infer(ck, in.v[in.count - 1]));
        b32 is_number = t->kind == Ty_Number && is_int(clang_getCanonicalType(type));
        if (is_number)
            return t;
        Ty *as = type_from_c(ck, type, 0);
        if (as->kind == Ty_Ptr && t->kind == Ty_Ptr)
            as->region = t->region; /* seen as something else, it is where it was */
        return as;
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

/* A parameter is a variable, too: p = &mine makes it point somewhere else, as
 * well. What it points to keeps its type */
internal Ty *param_type(Checker *ck, Ty *given) {
    if (given->kind != Ty_Ptr || !given->region->is)
        return given;
    Ty *t = pointer_to(ck, given->inner, given->read_only);
    Region_Add(ck->l->arena, &t->region->set, given->region->is);
    return t;
}

internal void check_function_body(Checker *ck, CXCursor fn) {
    ck->function = cx_string(ck->l->arena, clang_getCursorSpelling(fn));
    ck->sig = find_sig(ck->l, ck->function);
    ck->own = (Bindings){ .fixed = b_true, .unsaid = Unsaid_Param };
    ck->result = &g_plain;
    ck->stack = new_origin(ck, Origin_Stack, Str8Lit(""));
    if (ck->sig && !ck->sig->sig.error.size) {
        SigType *param = ck->sig->sig.type->params;
        int count = clang_Cursor_getNumArguments(fn);
        for (int i = 0; i < count && param; i++, param = param->next) {
            Variable *v = PushStruct(ck->l->arena, Variable);
            v->decl = clang_getCanonicalCursor(clang_Cursor_getArgument(fn, (unsigned)i));
            v->type = param_type(ck, type_from_sig(ck, param, &ck->own));
            v->next = ck->variables;
            ck->variables = v;
        }
        SigType *result = ck->sig->sig.type->inner;
        ck->own.result = result->own ? ResultRegion_New : ResultRegion_Static;
        ck->own.unsaid = Unsaid_Open;
        ck->result = type_from_sig(ck, result, &ck->own);
        ck->own.result = ResultRegion_None;
        for (SigWhere *w = ck->sig->sig.where; w; w = w->next) {
            Region *r = binding_of(ck, &ck->own, w->left)->region;
            if (w->kind == Where_NotScratch && r->is)
                r->is->no_scratch = b_true;
        }
    }
    clang_visitChildren(fn, walk_child, ck);
    ck->function = (String8){ 0 };
    ck->stack = 0;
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

BrandFacts Brand_Check(Lint *l) {
    Checker *ck = PushStruct(l->arena, Checker);
    ck->l = l;
    ck->solver.l = l;
    ck->result = &g_plain;
    clang_visitChildren(clang_getTranslationUnitCursor(l->tu), look_top, ck);
    Solve_All(&ck->solver);
    return (BrandFacts){ &ck->solver, ck->variables, ck->uses };
}
