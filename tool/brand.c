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
#include "names.h"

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
    Unsaid_Shared, /* the same all through: what Slice makes has one 'r */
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
    String8 shared_name; /* Unsaid_Shared: the 'r of what is in the slice */
    String8 place_name;  /* and of the slice itself; one and the same, if its type takes only one */
    b32 by_name;         /* Unsaid_Shared: more places than two, and a parameter's name says which */
    ResultRegion result;
    b32 fresh;   /* ResultRegion_New: on top of no other arena */
    CXCursor at; /* the call */
    Bound *bounds;
    b32 fixed; /* a new 'a is fixed (in the function itself), not open (in a call of it) */
} Bindings;

/* e.kind == Entry_Dir has been asked, and it was so: what `path` hides is `brand` */
typedef struct Fact Fact;
struct Fact {
    Fact *next;
    String8 path;
    String8 brand;
};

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
    b32 quiet;   /* looked at a second time: nothing is said */
    Fact *facts; /* what the ifs around this place have asked */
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
    if (inner->kind == Ty_Function)
        return inner; /* f and &f are one */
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

/* an ArenaTemp, or something that owns one, lies on an arena that was there before.
 * All else that is own has memory of its own */
internal b32 lies_on_another(Checker *ck, String8 type) {
    if (Str8Match(type, Str8Lit("ArenaTemp")))
        return b_true;
    for (SigNode *n = ck->l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Field && !n->sig.error.size && Str8Match(n->sig.owner, type) && Kind_IsOwn(n) &&
            !Str8Match(Kind_HeadOf(n->sig.type), type) && lies_on_another(ck, Kind_HeadOf(n->sig.type)))
            return b_true;
    return b_false;
}

internal Region *new_scope(Checker *ck, CXCursor call, b32 fresh) {
    Origin *o = new_origin(ck, Origin_Scope, Str8Lit(""));
    o->line = place_of(ck->l, clang_getCursorLocation(call)).line;
    o->order = ++ck->scope_count;
    o->fresh = fresh;
    return Region_Of(ck->l->arena, o);
}

/* what a new 'r stands for */
internal Region *new_region(Checker *ck, Bindings *in, String8 name) {
    b32 in_call = !in->fixed;
    if (in->result == ResultRegion_Static)
        return static_region(ck);
    if (in->result == ResultRegion_New && in_call)
        return new_scope(ck, in->at, in->fresh);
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
    b->type = new_type(ck, in->fixed ? Ty_Abstract : Ty_Open);
    if (in->fixed) {
        b->type->name = name;
        String8 said = Str8F(ck->l->arena, "an arena in %.*s", Str8Expand(name));
        b->type->region = Region_Of(ck->l->arena, new_origin(ck, Origin_Param, said));
    }
    b->region = new_region(ck, in, name);
    b->next = in->first;
    in->first = b;
    return b;
}

internal Region *unsaid_region(Checker *ck, Bindings *in, b32 is_place) {
    switch (in ? in->unsaid : Unsaid_Open) {
    case Unsaid_Param:
        return Region_Of(ck->l->arena, new_origin(ck, Origin_Param, Str8Lit("a place not said")));
    case Unsaid_Static:
        return static_region(ck);
    case Unsaid_Shared:
        return binding_of(ck, in, is_place && in->place_name.size ? in->place_name : in->shared_name)->region;
    case Unsaid_Open:
        break;
    }
    return Region_New(ck->l->arena);
}

internal u32 count_regions(SigNode *type) {
    u32 count = 0;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        count += Kind_IsRegion(p) != 0;
    return count;
}

/* the at-th of a type's regions, from 1 on */
internal SigParam *region_param(SigNode *type, u32 at) {
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        if (Kind_IsRegion(p) && !--at)
            return p;
    return 0;
}

/* a named type, its brands by the names of its parameters: what Slice
 * makes of Hash shares its 'k. Of a slice's two regions, the first is where what
 * is in it points, and the last where it is itself; an arena is for the slice */
internal Ty *named_type(Checker *ck, String8 name, Bindings *in) {
    Ty *t = Solve_NewNamed(&ck->solver, name);
    b32 shares = in && in->unsaid == Unsaid_Shared;
    u32 regions = count_regions(Kind_FindType(ck->l, name));
    u32 at = 0;
    for (BrandList *b = t->brands; b; b = b->next) {
        if (b->region) {
            at++;
            SigParam *p = in && in->by_name ? region_param(Kind_FindType(ck->l, name), at) : 0;
            b->region = p && !b->makes ? binding_of(ck, in, p->name)->region
                                       : unsaid_region(ck, in, b->makes || (regions > 1 && at == regions));
        } else if (shares) {
            b->brand = binding_of(ck, in, b->brand->name)->brand;
        }
    }
    return t;
}

/* a named type, or the number a newtype is */
internal Ty *type_of_name(Checker *ck, String8 name, Bindings *in) {
    Ty *t = named_type(ck, name, in);
    b32 is_number = Kind_IsNumber(Kind_FindType(ck->l, name));
    return is_number ? Solve_NewNumber(&ck->solver, Number_New, t) : t;
}

/* is_place: a pointer here is where the slice is. Those in it are where its items
 * point */
internal Ty *type_at(Checker *ck, CXType c, Bindings *in, b32 is_place) {
    CXType plain = clang_getCanonicalType(c);
    CXType element = clang_getArrayElementType(plain);
    if (plain.kind == CXType_Pointer || element.kind != CXType_Invalid) {
        /* by the type as written, if it is written as one: its typedef's name matters */
        CXType to = plain.kind == CXType_Pointer ? clang_getPointeeType(c) : clang_getArrayElementType(c);
        if (to.kind == CXType_Invalid)
            to = plain.kind == CXType_Pointer ? clang_getPointeeType(plain) : element;
        Ty *t = pointer_to(ck, type_at(ck, to, in, b_false), clang_isConstQualifiedType(to) != 0);
        t->region = unsaid_region(ck, in, is_place);
        return t;
    }
    String8 name = Kind_NameOf(ck->l, c);
    if (plain.kind == CXType_Record || Kind_FindType(ck->l, name))
        return type_of_name(ck, name, in);
    if (is_int(plain))
        return Solve_NewNumber(&ck->solver, Number_Plain, 0);
    return &g_plain;
}

internal Ty *type_from_c(Checker *ck, CXType c, Bindings *in) {
    return type_at(ck, c, in, b_true);
}

/* u32 and the like, but for a newtype */
internal b32 is_c_number(Checker *ck, String8 name) {
    if (Kind_FindType(ck->l, name))
        return b_false;
    if (Str8Match(name, Str8Lit("char")) || Str8Match(name, Str8Lit("int")))
        return b_true;
    for (NamedType *t = ck->l->types; t; t = t->next)
        if (Str8Match(t->name, name))
            return is_int(clang_getCanonicalType(t->type));
    return b_false;
}

/* DIR and struct __dirstream are one struct: the name its values have here */
internal String8 one_name(Checker *ck, String8 name) {
    if (Kind_FindType(ck->l, name))
        return name;
    for (NamedType *t = ck->l->types; t; t = t->next) {
        b32 is_it = Str8Match(t->name, name) && clang_getCanonicalType(t->type).kind == CXType_Record;
        String8 one = is_it ? Kind_NameOf(ck->l, t->type) : (String8){ 0 };
        if (one.size)
            return one;
    }
    return name;
}

internal Bound *bound_before(Checker *ck, Bound *rest, Brand *brand, String8 group) {
    Bound *b = PushStruct(ck->l->arena, Bound);
    b->next = rest;
    b->brand = brand;
    b->group = group;
    return b;
}

/* the kind of a type's parameter, by its place */
internal String8 kind_at(Checker *ck, String8 type, u32 place) {
    SigParam *p = Kind_ParamAt(Kind_FindType(ck->l, type), place);
    return p ? p->of : (String8){ 0 };
}

/* `kind`: what the type takes. Of a 'k used in two types it is the narrower */
internal Brand *brand_from_arg(Checker *ck, SigType *arg, Bindings *in, String8 kind) {
    if (!Str8HasPrefix(arg->name, Str8Lit("'")))
        return Solve_NewBrand(&ck->solver, Brand_Named, arg->name);
    Brand *brand = binding_of(ck, in, arg->name)->brand;
    if (brand->kind == Brand_Fixed) {
        String8 bound = arg->bound.size ? arg->bound : kind;
        if (!brand->bound.size || Kind_Holds(ck->l, brand->bound, bound))
            brand->bound = bound;
        return brand;
    }
    if (!arg->bound.size)
        return brand;
    /* in a call: a brand of its own, that must be under the bound */
    in->bounds = bound_before(ck, in->bounds, brand, arg->bound);
    return brand;
}

internal Region *region_from_arg(Checker *ck, String8 name, Bindings *in) {
    if (Str8Match(name, Str8Lit("static")))
        return static_region(ck);
    return binding_of(ck, in, name)->region;
}

internal Ty *type_from_sig(Checker *ck, SigType *t, Bindings *in);

/* a list needs its own: a type may be shared, as an 'a is */
internal Ty *param_of_function(Checker *ck, SigType *t, Bindings *in) {
    /* where its pointers point is for who calls it to say */
    UnsaidRegion unsaid = in->unsaid;
    in->unsaid = Unsaid_Open;
    Ty *shared = type_from_sig(ck, t, in);
    in->unsaid = unsaid;
    Ty *p = new_type(ck, Ty_Open);
    p->inner = shared;
    return p;
}

internal Ty *type_from_sig(Checker *ck, SigType *t, Bindings *in) {
    switch (t->kind) {
    case SigType_Const:
        return type_from_sig(ck, t->inner, in);
    case SigType_Option: {
        Ty *of = type_from_sig(ck, t->inner, in);
        if (of->kind == Ty_Number && of->number->state == Number_New)
            of->number->maybe = b_true;
        return of;
    }
    case SigType_Ptr: {
        Ty *p = pointer_to(ck, type_from_sig(ck, t->inner, in), t->inner->kind == SigType_Const);
        p->region = unsaid_region(ck, in, b_true);
        return p;
    }
    case SigType_Var:
        return binding_of(ck, in, t->name)->type;
    case SigType_Fn: {
        Ty *f = new_type(ck, Ty_Function);
        Ty **last = &f->params;
        for (SigType *p = t->params; p; p = p->next) {
            *last = param_of_function(ck, p, in);
            last = &(*last)->next;
        }
        f->result = type_from_sig(ck, t->inner, in);
        return f;
    }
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
    name = one_name(ck, name);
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
            b->brand = brand_from_arg(ck, arg, in, kind_at(ck, name, count));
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

/* a struct's 'a: what they are in `base` */
internal Bindings bindings_of(Checker *ck, Ty *base) {
    Bindings in = { 0 };
    SigNode *type = Kind_FindType(ck->l, base->name);
    BrandList *b = base->brands;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next) {
        Binding *is = binding_of(ck, &in, p->name);
        if (p->hidden) {
            /* some 'k: nothing is known but its kind */
            is->brand = Solve_NewBrand(&ck->solver, Brand_Named, p->of);
            continue;
        }
        if (!b)
            break;
        if (b->region)
            is->region = b->region;
        else
            is->brand = b->brand;
        b = b->next;
    }
    return in;
}

/* a field of `base`: as written, the struct's 'a being base's brands. hidden: what
 * its ?'k is, or 0 if it can't be known */
internal Ty *field_type(Checker *ck, Ty *base, CXCursor field, Brand *hidden) {
    base = Solve_Known(base);
    if (base->kind == Ty_Ptr)
        base = Solve_Known(base->inner);
    CXCursor record = clang_getCursorSemanticParent(field);
    b32 is_named = base->kind == Ty_Named;
    String8 owner = is_named ? base->name : Kind_NameOf(ck->l, clang_getCursorType(record));
    SigNode *type = Kind_FindType(ck->l, owner);
    Bindings in = { 0 };
    if (is_named)
        in = bindings_of(ck, base);

    if (hidden)
        for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
            if (p->hidden)
                binding_of(ck, &in, p->name)->brand = hidden;

    SigNode *written = Kind_FindField(ck->l, owner, cx_string(ck->l->arena, clang_getCursorSpelling(field)));
    if (written)
        return type_from_sig(ck, written->sig.type, &in);
    /* what Slice makes: v points into the slice's 'r. Else nothing is known */
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next) {
        if (Kind_IsRegion(p) && !in.shared_name.size)
            in.shared_name = p->name;
        if (Kind_IsRegion(p))
            in.place_name = p->name;
    }
    in.unsaid = in.shared_name.size ? Unsaid_Shared : Unsaid_Open;
    return type_from_c(ck, clang_getCursorType(field), &in);
}

/* ---- what an if has asked ---- */

/* e->kind == CONSTANT: the path of e, the constant's brand and its enum */
typedef struct {
    String8 path, brand;
    CXType tag;
} TagTest;

internal TagTest tag_test(Checker *ck, CXCursor tag, CXCursor constant) {
    TagTest none = { 0 };
    tag = strip(tag);
    constant = strip(constant);
    Children in = children_of(tag);
    CXCursor to = clang_getCursorReferenced(constant);
    if (clang_getCursorKind(tag) != CXCursor_MemberRefExpr || !in.count ||
        clang_getCursorKind(constant) != CXCursor_DeclRefExpr || clang_getCursorKind(to) != CXCursor_EnumConstantDecl)
        return none;
    SigNode *n = Kind_FindConst(ck->l, cx_string(ck->l->arena, clang_getCursorSpelling(to)));
    /* the field is the tag of what is hidden: STRUCT.kind : EntryKind 'k */
    CXCursor field = clang_getCursorReferenced(tag);
    String8 owner = Kind_NameOf(ck->l, clang_getCursorType(clang_getCursorSemanticParent(field)));
    SigNode *type = Kind_FindType(ck->l, owner);
    SigNode *written = Kind_FindField(ck->l, owner, cx_string(ck->l->arena, clang_getCursorSpelling(field)));
    b32 tells = b_false;
    for (SigParam *p = type && written ? type->sig.params : 0; p; p = p->next)
        tells |= p->hidden && written->sig.type->kind == SigType_Arg && Str8Match(written->sig.type->name, p->name);
    if (!n || !tells || n->sig.type->kind != SigType_Arg)
        return none;
    return (TagTest){ Path_Of(ck->l, in.v[0]), n->sig.type->name,
                      clang_getCursorType(clang_getCursorSemanticParent(to)) };
}

typedef struct {
    Checker *ck;
    String8 without; /* a brand */
    String8 left;    /* the smallest that holds all others; empty: there is none */
    b32 any;
} BrandsLeft;

internal enum CXChildVisitResult look_brand_left(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    BrandsLeft *b = data;
    Lint *l = b->ck->l;
    SigNode *n = Kind_FindConst(l, cx_string(l->arena, clang_getCursorSpelling(c)));
    if (!n || n->sig.type->kind != SigType_Arg) {
        b->any = b_true;
        return CXChildVisit_Continue;
    }
    String8 brand = n->sig.type->name;
    if (Str8Match(brand, b->without) || Str8Match(brand, b->left))
        return CXChildVisit_Continue;
    b->left = b->left.size ? Kind_GroupOf(l, b->left, brand) : brand;
    b->any |= !b->left.size;
    return CXChildVisit_Continue;
}

/* what is known where `condition` came out as `is_true`, before `rest` */
internal Fact *facts_of(Checker *ck, CXCursor condition, b32 is_true, Fact *rest) {
    condition = strip(condition);
    Children in = children_of(condition);
    enum CXCursorKind k = clang_getCursorKind(condition);
    if (k == CXCursor_UnaryOperator && in.count == 1 &&
        clang_getCursorUnaryOperatorKind(condition) == CXUnaryOperator_LNot)
        return facts_of(ck, in.v[0], !is_true, rest);
    if (k != CXCursor_BinaryOperator || in.count != 2)
        return rest;
    enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(condition);
    /* both of a && b are so; of !(a || b), neither is */
    if (op == (is_true ? CXBinaryOperator_LAnd : CXBinaryOperator_LOr))
        return facts_of(ck, in.v[1], is_true, facts_of(ck, in.v[0], is_true, rest));
    if (op != CXBinaryOperator_EQ && op != CXBinaryOperator_NE)
        return rest;
    TagTest test = tag_test(ck, in.v[0], in.v[1]);
    if (!test.path.size)
        test = tag_test(ck, in.v[1], in.v[0]);
    if (!test.path.size)
        return rest;
    String8 brand = test.brand;
    if ((op == CXBinaryOperator_EQ) != is_true) {
        BrandsLeft left = { .ck = ck, .without = test.brand };
        clang_visitChildren(clang_getTypeDeclaration(clang_getCanonicalType(test.tag)), look_brand_left, &left);
        if (left.any || !left.left.size)
            return rest;
        brand = left.left;
    }
    Fact *f = PushStruct(ck->l->arena, Fact);
    f->next = rest;
    f->path = test.path;
    f->brand = brand;
    return f;
}

/* what `base` hides, if an if around here has asked */
internal Brand *known_here(Checker *ck, CXCursor base) {
    if (!ck->facts)
        return 0;
    String8 path = Path_Of(ck->l, base);
    for (Fact *f = ck->facts; f && path.size; f = f->next)
        if (Str8Match(f->path, path))
            return Solve_NewBrand(&ck->solver, Brand_Named, f->brand);
    return 0;
}

/* something is written to `path`: what was asked of it, or of what is in it, is
 * no longer known */
internal void forget(Checker *ck, String8 path) {
    Fact *kept = 0;
    for (Fact *f = ck->facts; f && path.size; f = f->next) {
        /* v[i], too, when i is another */
        String8 as_index = Str8Cat3(ck->l->arena, Str8Lit("["), path, Str8Lit("]"));
        if (Path_IsIn(f->path, path) || Path_IsIn(path, f->path) || has_substr(f->path, as_index))
            continue;
        Fact *copy = PushStruct(ck->l->arena, Fact);
        *copy = *f;
        copy->next = kept;
        kept = copy;
    }
    if (path.size)
        ck->facts = kept;
}

/* `c`, where `condition` came out so */
internal Ty *under(Checker *ck, CXCursor condition, b32 is_true, CXCursor c) {
    Fact *before = ck->facts;
    ck->facts = facts_of(ck, condition, is_true, before);
    Ty *t = &g_plain;
    if (clang_isExpression(clang_getCursorKind(c)))
        t = infer(ck, c);
    else
        walk(ck, c);
    ck->facts = before;
    return t;
}

/* ---- expressions ---- */

typedef struct {
    Checker *ck;
    Ty *target;
    String8 owner;
    CXCursor *fields; /* a struct's, for values given in order */
    u32 field_count, at;
    Brand *hidden; /* one for all its fields: a tag and what it tells must agree */
} InitWalk;

/* the field on the left owns what is put in it */
internal b32 owns_it(Checker *ck, CXCursor left) {
    left = strip(left);
    if (clang_getCursorKind(left) != CXCursor_MemberRefExpr)
        return b_false;
    CXCursor field = clang_getCursorReferenced(left);
    String8 owner = Kind_NameOf(ck->l, clang_getCursorType(clang_getCursorSemanticParent(field)));
    return Kind_IsOwn(Kind_FindField(ck->l, owner, cx_string(ck->l->arena, clang_getCursorSpelling(field))));
}

internal void put_in(Checker *ck, Ty *have, Ty *want, CXCursor at, b32 is_own, String8 what) {
    if (is_own && is_looked_at(ck, at))
        Solve_Move(&ck->solver, have, want, at, what);
    else
        goes(ck, have, want, at, what);
}

internal enum CXVisitorResult take_field(CXCursor field, CXClientData data) {
    InitWalk *w = data;
    if (w->fields)
        w->fields[w->field_count] = field;
    w->field_count++;
    return CXVisit_Continue;
}

internal void init_value(Checker *ck, CXCursor c, Ty *target, b32 is_own, String8 what);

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
        b32 is_own = Kind_IsOwn(Kind_FindField(ck->l, w->owner, name));
        init_value(ck, value, field_type(ck, w->target, field, w->hidden), is_own, what);
    } else if (w->target->kind == Ty_Ptr) {
        init_value(ck, value, w->target->inner, b_false, Str8Lit("the array")); /* { a, b } */
    } else {
        walk(ck, value);
    }
    return CXChildVisit_Continue;
}

internal void init_list(Checker *ck, CXCursor c, Ty *target) {
    CXType type = clang_getCanonicalType(clang_getCursorType(c));
    InitWalk w = { .ck = ck, .target = Solve_Known(target) };
    w.hidden = Solve_NewBrand(&ck->solver, Brand_Open, Str8Lit(""));
    w.hidden->strict = b_true;
    if (type.kind == CXType_Record) {
        w.owner = w.target->kind == Ty_Named ? w.target->name : Kind_NameOf(ck->l, clang_getCursorType(c));
        clang_Type_visitFields(type, take_field, &w);
        w.fields = PushArray(ck->l->arena, CXCursor, w.field_count + 1);
        w.field_count = 0;
        clang_Type_visitFields(type, take_field, &w);
    }
    clang_visitChildren(c, look_init_part, &w);
}

internal void init_value(Checker *ck, CXCursor c, Ty *target, b32 is_own, String8 what) {
    if (clang_getCursorKind(c) == CXCursor_InitListExpr)
        init_list(ck, c, target);
    else
        put_in(ck, infer(ck, c), target, c, is_own, what);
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

/* ---- what a call can make things in ----
 * A function makes things in the arenas it is handed, and in no others: static
 * ones and scratch of its own aside. So what it does to the arenas of who
 * calls it can be seen by its arguments, however deep the arena is in them. */

typedef struct RegionList RegionList;
struct RegionList {
    RegionList *next;
    Region *region;
    b32 inside; /* in a struct, or in an 'a */
};

typedef struct NameList NameList;
struct NameList {
    NameList *next;
    String8 name;
};

internal void add_arena(Checker *ck, RegionList **list, Region *region, b32 inside) {
    RegionList *r = PushStruct(ck->l->arena, RegionList);
    r->region = region;
    r->inside = inside;
    r->next = *list;
    *list = r;
}

/* above: the structs this one is in, so that a list of itself comes to an end */
internal void arenas_in(Checker *ck, Ty *t, NameList *above, RegionList **list) {
    t = Solve_Known(t);
    if (t->kind == Ty_Ptr) {
        arenas_in(ck, t->inner, above, list);
        return;
    }
    if (t->kind == Ty_Abstract) {
        add_arena(ck, list, t->region, b_true);
        return;
    }
    if (t->kind != Ty_Named)
        return;
    for (BrandList *b = t->brands; b; b = b->next) {
        if (!b->makes)
            continue;
        add_arena(ck, list, b->region, above != 0);
        return;
    }
    for (NameList *n = above; n; n = n->next)
        if (Str8Match(n->name, t->name))
            return;
    NameList here = { .next = above, .name = t->name };
    for (SigNode *n = ck->l->sigs; n; n = n->next) {
        if (n->sig.kind != Sig_Field || n->sig.error.size || !Str8Match(n->sig.owner, t->name))
            continue;
        Bindings in = bindings_of(ck, t);
        arenas_in(ck, type_from_sig(ck, n->sig.type, &in), &here, list);
    }
}

/* while a scope is open, own.c looks at these */
internal void note_arenas(Checker *ck, Ty *t, CXCursor arg) {
    if (!is_looked_at(ck, arg))
        return;
    RegionList *list = 0;
    arenas_in(ck, t, 0, &list);
    for (RegionList *r = list; r; r = r->next) {
        ArenaUse *use = PushStruct(ck->l->arena, ArenaUse);
        use->arg = arg;
        use->region = r->region;
        use->inside = r->inside;
        use->next = ck->uses;
        ck->uses = use;
    }
}

internal b32 is_abstract(SigType *t) {
    while (t->kind == SigType_Ptr || t->kind == SigType_Const || t->kind == SigType_Option || t->kind == SigType_Arg)
        t = t->inner;
    return t->kind == SigType_Var;
}

/* 'a ptr, and no function that would know what it is: it is only handed on, or
 * its bytes are copied */
internal b32 is_opaque(SigNode *sig, SigType *param) {
    b32 takes_function = b_false;
    for (SigType *p = sig->sig.type->params; p; p = p->next) {
        SigType *t = p;
        while (t->kind == SigType_Ptr || t->kind == SigType_Option)
            t = t->inner;
        takes_function |= t->kind == SigType_Fn;
    }
    return is_abstract(param) && !takes_function;
}

/* where 's != 'c, 's = scratch, 'r != scratch, 'a != scratch */
internal void keep_where(Checker *ck, SigNode *sig, Bindings *in, CXCursor at, String8 name) {
    Arena *arena = ck->l->arena;
    for (SigWhere *w = sig->sig.where; w; w = w->next) {
        Binding *is = binding_of(ck, in, w->left);
        Region *left = Region_Known(is->region);
        if (w->kind == Where_Scratch && left->is)
            left->is->scratch = b_true;
        if (w->kind == Where_Apart && left->is)
            left->is->apart = binding_of(ck, in, w->right)->region;
        if (w->kind != Where_NotScratch || !is_looked_at(ck, at))
            continue;
        String8 what = Str8F(arena, "%.*s of '%.*s'", Str8Expand(w->left), Str8Expand(name));
        Solve_NoScratch(&ck->solver, left, at, what);
        RegionList *list = 0;
        arenas_in(ck, is->type, 0, &list);
        for (RegionList *r = list; r; r = r->next)
            Solve_NoScratch(&ck->solver, r->region, at, Str8Cat2(arena, Str8Lit("an arena in "), what));
    }
}

/* C lets any pointer be a void *, and a signature may know better */
internal void look_through_void(Checker *ck, Ty *have, Ty *want, CXCursor arg, String8 what) {
    CXType c = clang_getCanonicalType(clang_getCursorType(strip(arg)));
    b32 is_void = c.kind == CXType_Pointer && clang_getPointeeType(c).kind == CXType_Void;
    have = Solve_Known(have);
    want = Solve_Known(want);
    if (!is_void || have->kind != Ty_Ptr || want->kind != Ty_Ptr || is_zero(arg) || !is_looked_at(ck, arg))
        return;
    Ty *in = Solve_Known(want->inner);
    /* unit ptr 'r: a void * of which it is only said where it points */
    b32 is_wanted = (in->kind == Ty_Named && !Str8Match(in->name, Str8Lit("unit"))) || in->kind == Ty_Number;
    TyKind given = Solve_Known(have->inner)->kind;
    if (is_wanted && (given == Ty_Plain || given == Ty_Abstract))
        report(ck->l, arg, "type",
               Str8F(ck->l->arena, "%.*s must be of a certain type, and it can't be seen of what type this void * is",
                     Str8Expand(what)));
}

/* a function that is not called here, but handed on */
internal Ty *type_of_function(Checker *ck, CXCursor at, CXCursor fn) {
    String8 name = cx_string(ck->l->arena, clang_getCursorSpelling(fn));
    SigNode *sig = find_sig(ck->l, name);
    if (!sig || sig->sig.error.size)
        return &g_plain;
    Bindings in = { .at = at };
    Ty *t = type_from_sig(ck, sig->sig.type, &in);
    keep_where(ck, sig, &in, at, name);
    return t;
}

/* fn(ctx), where fn is a variable: all that is in ctx is in its hands */
internal Ty *call_of_value(Checker *ck, CXCursor c, Ty *fn) {
    fn = Solve_Known(fn);
    Ty *param = fn->kind == Ty_Function ? fn->params : 0;
    int count = clang_Cursor_getNumArguments(c);
    for (int i = 0; i < count; i++) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        Ty *have = infer(ck, arg);
        if (param)
            goes(ck, have, param, arg, Str8F(ck->l->arena, "argument %d of the function", i + 1));
        param = param ? param->next : 0;
        note_arenas(ck, have, arg);
    }
    return fn->kind == Ty_Function ? fn->result : type_from_c(ck, clang_getCursorType(c), 0);
}

internal enum CXVisitorResult look_for_v(CXCursor field, CXClientData data) {
    CXCursor *v = data;
    ArenaTemp t = ScratchGet(0, 0);
    if (Str8Match(cx_string(t.arena, clang_getCursorSpelling(field)), Str8Lit("v")))
        *v = field;
    ScratchRelease(t);
    return CXVisit_Continue;
}

/* HashSliceSort(ids, order): order is given two of what is in ids */
internal Ty *order_of(Checker *ck, Ty *slice, CXType sort) {
    CXCursor v = clang_getNullCursor();
    clang_Type_visitFields(clang_getCanonicalType(clang_getArgType(sort, 0)), look_for_v, &v);
    if (clang_Cursor_isNull(v))
        return &g_plain;
    Ty *items = Solve_Known(field_type(ck, slice, v, 0));
    Ty *f = new_type(ck, Ty_Function);
    for (u32 i = 0; i < 2; i++) {
        Ty *param = new_type(ck, Ty_Open);
        param->inner = pointer_to(ck, items->inner, b_true);
        param->next = f->params;
        f->params = param;
    }
    f->result = Solve_NewNumber(&ck->solver, Number_Plain, 0);
    return f;
}

/* what Slice makes has the slice for its first parameter, or its result */
/* is it the array that NamePush and the like are for? */
internal b32 is_array_of(Checker *ck, String8 function, CXType c) {
    String8 array = Kind_NameOf(ck->l, c);
    String8 does = Str8Skip(function, array.size);
    return array.size && Str8HasPrefix(function, array) &&
           (Str8Match(does, Str8Lit("Push")) || Str8Match(does, Str8Lit("PushInPlace")) ||
            Str8Match(does, Str8Lit("Release")) || Str8Match(does, Str8Lit("Cut")) ||
            Str8Match(does, Str8Lit("CutInPlace")));
}

/* of the types in fn the one with the most places: what Slice and the like made */
internal SigNode *made_type(Checker *ck, CXCursor fn) {
    CXType type = clang_getCursorType(fn);
    SigNode *most = Kind_FindType(ck->l, Kind_NameOf(ck->l, clang_getResultType(type)));
    for (int i = 0; i < clang_getNumArgTypes(type); i++) {
        CXType c = clang_getArgType(type, (unsigned)i);
        CXType to = clang_getPointeeType(c);
        SigNode *n = Kind_FindType(ck->l, Kind_NameOf(ck->l, to.kind == CXType_Invalid ? c : to));
        if (count_regions(n) > count_regions(most))
            most = n;
    }
    return most;
}

/* what is given by a pointer that can be written through may be another after */
internal void forget_given(Checker *ck, CXCursor call) {
    for (int i = 0; ck->facts && i < clang_Cursor_getNumArguments(call); i++) {
        CXCursor arg = clang_Cursor_getArgument(call, (unsigned)i);
        CXType c = clang_getCanonicalType(clang_getCursorType(arg));
        if (c.kind == CXType_Pointer && !clang_isConstQualifiedType(clang_getPointeeType(c)))
            forget(ck, Path_Of(ck->l, arg));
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
        Ty **haves = PushArray(ck->l->arena, Ty *, (usize)Max(count, 0) + 1);
        b32 *is_reached = PushArray(ck->l->arena, b32, (usize)Max(count, 0) + 1);
        for (int i = 0; i < count; i++) {
            CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
            Ty *have = infer(ck, arg);
            if (param) {
                in.bounds = 0;
                Ty *want = type_from_sig(ck, param, &in);
                goes(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
                keep_bounds(ck, &in, want, arg, argument_said(ck, name, (u32)i + 1));
                look_through_void(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
                /* what is own is given up there, and not made in */
                is_reached[i] = !param->own && !is_opaque(sig, param);
                haves[i] = have;
                param = param->next;
            }
        }
        /* only now is each 'a known */
        for (int i = 0; i < count; i++)
            if (is_reached[i])
                note_arenas(ck, haves[i], clang_Cursor_getArgument(c, (unsigned)i));
        SigType *result = sig->sig.type->inner;
        in.result = result->own ? ResultRegion_New : ResultRegion_Static;
        in.fresh = result->own && !lies_on_another(ck, Kind_HeadOf(result));
        Ty *type = type_from_sig(ck, result, &in);
        keep_where(ck, sig, &in, c, name);
        return type;
    }
    Children parts = children_of(c);
    if (!is_function && parts.count)
        return call_of_value(ck, c, infer(ck, parts.v[0]));

    /* what Slice makes: each 'k in its types is the same one, and so is where it lives */
    b32 made = is_function && made_by_library(ck->l, fn);
    if (made) {
        in.unsaid = Unsaid_Shared;
        in.shared_name = Str8Lit("'r");
        SigNode *of = made_type(ck, fn);
        u32 regions = count_regions(of);
        in.place_name = regions > 1 ? Str8Lit("'place") : in.shared_name;
        in.by_name = regions > 2;
        if (in.by_name)
            in.place_name = region_param(of, regions)->name;
    }
    CXType type = clang_getCursorType(fn);
    Ty *first = &g_plain;
    for (int i = 0; i < count; i++) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        Ty *have = infer(ck, arg);
        if (made && i < clang_getNumArgTypes(type)) {
            CXType wanted = clang_getArgType(type, (unsigned)i);
            Ty *want = type_at(ck, wanted, &in, b_false);
            if (i == 0)
                first = have;
            if (i == 1 && Str8Match(Str8Suffix(name, 4), Str8Lit("Sort")))
                want = order_of(ck, first, type);
            /* the array itself may be anywhere, and an item that is a pointer may not */
            if (want->kind == Ty_Ptr && (i == 0 || is_array_of(ck, name, clang_getPointeeType(wanted))))
                want->region = Region_New(ck->l->arena);
            goes(ck, have, want, arg, argument_said(ck, name, (u32)i + 1));
            note_arenas(ck, have, arg);
        }
    }
    if (made && Kind_IsHeapPush(name, count)) {
        /* it is in new memory now, and that is the array's */
        Ty *from = pointer_to(ck, &g_plain, b_false);
        Ty *to = pointer_to(ck, &g_plain, b_false);
        from->region = new_scope(ck, c, b_true);
        to->region = binding_of(ck, &in, in.place_name)->region;
        Solve_Move(&ck->solver, from, to, c, Str8Lit("what the array holds"));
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
    enum CXBinaryOperatorKind logic = clang_getCursorBinaryOperatorKind(c);
    b32 writes = logic == CXBinaryOperator_Assign || clang_getCursorKind(c) == CXCursor_CompoundAssignOperator;
    b32 is_logic = logic == CXBinaryOperator_LAnd || logic == CXBinaryOperator_LOr;
    Ty *left = &g_plain;
    Ty *right = &g_plain;
    if (writes) {
        /* what was known holds for what is read, and no more for what is written */
        right = infer(ck, in.v[1]);
        forget(ck, Path_Of(ck->l, in.v[0]));
        left = infer(ck, in.v[0]);
    } else {
        left = infer(ck, in.v[0]);
        right = is_logic ? under(ck, in.v[0], logic == CXBinaryOperator_LAnd, in.v[1]) : infer(ck, in.v[1]);
    }
    b32 on_pointer = is_pointer(clang_getCursorType(c));
    b32 on_number = is_int(clang_getCanonicalType(clang_getCursorType(c)));
    enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(c);
    b32 is_add = op == CXBinaryOperator_Add || op == CXBinaryOperator_AddAssign;
    b32 is_sub = op == CXBinaryOperator_Sub || op == CXBinaryOperator_SubAssign;
    if (op == CXBinaryOperator_Assign) {
        put_in(ck, right, left, in.v[1], owns_it(ck, in.v[0]), Str8Lit("the place it is put in"));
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
        forget(ck, Path_Of(ck->l, of));
        return t;
    case CXUnaryOperator_Extension:
        return t;
    case CXUnaryOperator_Minus:
    case CXUnaryOperator_Not:
        return t->kind == Ty_Number ? arithmetic(ck, NumberOp_Other, t, t, of) : t;
    default:
        return &g_plain;
    }
}

/* ix->nodes[i], where nodes is indexed `by Ix node`: a number that means something
 * else is no place in it. One without a meaning may be any */
internal void look_at_index(Checker *ck, CXCursor table, Ty *index, CXCursor at) {
    CXCursor member = strip(table);
    if (clang_getCursorKind(member) != CXCursor_MemberRefExpr || !is_looked_at(ck, at))
        return;
    CXCursor field = clang_getCursorReferenced(member);
    Arena *arena = ck->l->arena;
    String8 owner = Kind_NameOf(ck->l, clang_getCursorType(clang_getCursorSemanticParent(field)));
    String8 name = cx_string(arena, clang_getCursorSpelling(field));
    SigNode *written = Kind_FindField(ck->l, owner, name);
    if (!written || !written->sig.by)
        return;
    Bindings none = { 0 };
    Ty *by = type_from_sig(ck, written->sig.by, &none);
    Solve_Say(&ck->solver, index, by, Relation_Compared, at,
              Str8F(arena, "the index of '%.*s.%.*s'", Str8Expand(owner), Str8Expand(name)));
}

internal Ty *infer(Checker *ck, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    CXType type = clang_getCursorType(c);
    Children in = children_of(c);
    if (k == CXCursor_CallExpr) {
        Ty *t = infer_call(ck, c);
        forget_given(ck, c);
        return t;
    }
    if (k == CXCursor_IntegerLiteral || k == CXCursor_CharacterLiteral)
        return Solve_OpenNumber(&ck->solver); /* a constant may be any number */
    if (k == CXCursor_DeclRefExpr) {
        CXCursor to = clang_getCursorReferenced(c);
        enum CXCursorKind what = clang_getCursorKind(to);
        SigNode *constant = what == CXCursor_EnumConstantDecl
                                ? Kind_FindConst(ck->l, cx_string(ck->l->arena, clang_getCursorSpelling(to)))
                                : 0;
        if (constant) {
            Bindings none = { 0 };
            return type_from_sig(ck, constant->sig.type, &none);
        }
        if (what == CXCursor_EnumConstantDecl)
            return Solve_OpenNumber(&ck->solver);
        if (what == CXCursor_FunctionDecl)
            return type_of_function(ck, c, to);
        return what == CXCursor_VarDecl || what == CXCursor_ParmDecl ? variable_type(ck, to) : &g_plain;
    }
    if (k == CXCursor_StringLiteral) {
        Bindings lasts = { .unsaid = Unsaid_Static };
        return type_from_c(ck, type, &lasts);
    }
    if (k == CXCursor_MemberRefExpr && in.count) {
        Ty *t = field_type(ck, infer(ck, in.v[0]), clang_getCursorReferenced(c), known_here(ck, in.v[0]));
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
        look_at_index(ck, in.v[0], index, in.v[1]);
        return array->kind == Ty_Ptr ? array->inner : &g_plain;
    }
    if (k == CXCursor_UnaryOperator && in.count == 1)
        return infer_unary(ck, c, in.v[0]);
    if (k == CXCursor_BinaryOperator || k == CXCursor_CompoundAssignOperator)
        return infer_operator(ck, c);
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        walk(ck, in.v[0]);
        Ty *yes = under(ck, in.v[0], b_true, in.v[1]);
        Ty *no = under(ck, in.v[0], b_false, in.v[2]);
        return either(ck, c, yes, no);
    }
    if (k == CXCursor_CStyleCastExpr && in.count && in.count <= ArrayCount(in.v)) {
        /* (u64)n is still what n is, and a cast to a pointer says nothing of it */
        Ty *t = Solve_Known(infer(ck, in.v[in.count - 1]));
        b32 is_number = t->kind == Ty_Number && is_int(clang_getCanonicalType(type));
        if (is_number)
            return t;
        Ty *as = type_from_c(ck, type, 0);
        if (as->kind != Ty_Ptr || t->kind != Ty_Ptr)
            return as;
        /* the void * of a thread function, of which its signature says what it is */
        Ty *from = Solve_Known(t->inner);
        if (from->kind == Ty_Named && as->inner->kind == Ty_Named && Str8Match(from->name, as->inner->name))
            return t;
        /* or of a comparison: *(u32 const *)a is still the Ix it is said to be */
        b32 is_new = from->kind == Ty_Number && from->number->state == Number_New;
        if (is_new && names_type(ck->l, from->number->is->name, clang_getPointeeType(clang_getCanonicalType(type))))
            return t;
        as->region = t->region; /* seen as something else, it is where it was */
        /* what the library's macros make is zeroed: any number may be 0 */
        b32 is_zeroed = spelled_in_library(ck->l, clang_getCursorLocation(c)) && as->inner->kind == Ty_Number;
        if (is_zeroed && as->inner->number->state == Number_Plain)
            as->inner = Solve_OpenNumber(&ck->solver);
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

internal enum CXChildVisitResult last_child(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    CXCursor *last = data;
    *last = c;
    return CXChildVisit_Continue;
}

/* does it never go on to what is after it? */
internal b32 leaves(CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k == CXCursor_CompoundStmt) {
        CXCursor last = clang_getNullCursor();
        clang_visitChildren(c, last_child, &last);
        return !clang_Cursor_isNull(last) && leaves(last);
    }
    return k == CXCursor_ReturnStmt || k == CXCursor_ContinueStmt || k == CXCursor_BreakStmt;
}

internal void walk(Checker *ck, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k == CXCursor_VarDecl) {
        Ty *type = variable_type(ck, c);
        CXCursor value = clang_Cursor_getVarDeclInitializer(c);
        if (!clang_Cursor_isNull(value)) {
            String8 name = cx_string(ck->l->arena, clang_getCursorSpelling(c));
            init_value(ck, value, type, b_false, Str8F(ck->l->arena, "'%.*s'", Str8Expand(name)));
        }
        return;
    }
    if (k == CXCursor_IfStmt) {
        Children in = children_of(c);
        if (in.count == 2 || in.count == 3) {
            walk(ck, in.v[0]);
            under(ck, in.v[0], b_true, in.v[1]);
            if (in.count == 3)
                under(ck, in.v[0], b_false, in.v[2]);
            /* if (e->kind != Entry_Dir) continue; : from here on it is one */
            if (in.count == 2 && leaves(in.v[1]))
                ck->facts = facts_of(ck, in.v[0], b_false, ck->facts);
            return;
        }
    }
    if (k == CXCursor_CompoundStmt || k == CXCursor_ForStmt || k == CXCursor_WhileStmt || k == CXCursor_DoStmt) {
        Fact *before = ck->facts;
        clang_visitChildren(c, walk_child, ck);
        ck->facts = before;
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
            Binding *is = binding_of(ck, &ck->own, w->left);
            if (w->kind != Where_NotScratch)
                continue;
            if (is->region->is)
                is->region->is->no_scratch = b_true;
            if (is->type->kind == Ty_Abstract)
                is->type->region->is->no_scratch = b_true;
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
