/* Whether each annotation is whole: a type has the arguments it takes, each of
 * its kind, and no field with a brand is left out (kind.h). */
#include "kind.h"
#include <cbelt.h>
#include "names.h"

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

/* the kind each 'a of one annotation has, by its first use */
typedef struct VarKind VarKind;
struct VarKind {
    VarKind *next;
    String8 name, kind;
};

/* ---- finding ---- */

internal SigNode *find_named(Lint *l, SigKind kind, String8 owner, String8 name) {
    for (SigNode *n = l->sigs; n; n = n->next) {
        b32 same = n->sig.kind == kind && Str8Match(n->sig.name, name) && Str8Match(n->sig.owner, owner);
        if (same && !n->sig.error.size)
            return n;
    }
    return 0;
}

SigNode *Kind_FindType(Lint *l, String8 name) {
    return find_named(l, Sig_Type, Str8Lit(""), name);
}

internal String8 without_struct(String8 name) {
    return Str8HasPrefix(name, Str8Lit("struct ")) ? Str8Skip(name, 7) : name;
}

b32 Kind_IsOwn(SigNode *field) {
    return field && field->sig.type && field->sig.type->own;
}

String8 Kind_HeadOf(SigType *t) {
    while (t->kind == SigType_Ptr || t->kind == SigType_Const || t->kind == SigType_Option || t->kind == SigType_Arg)
        t = t->inner;
    return t->kind == SigType_Name ? without_struct(t->name) : (String8){ 0 };
}

b32 Kind_IsPtr(SigType *t) {
    for (; t; t = t->inner)
        if (t->kind == SigType_Ptr)
            return b_true;
        else if (t->kind != SigType_Const && t->kind != SigType_Option && t->kind != SigType_Arg)
            return b_false;
    return b_false;
}

SigNode *Kind_FindField(Lint *l, String8 owner, String8 name) {
    return find_named(l, Sig_Field, owner, name);
}

b32 Kind_IsRegion(SigParam *p) {
    return Str8Match(p->of, Str8Lit("region"));
}

b32 Kind_IsNumber(SigNode *type) {
    return type && type->sig.kind == Sig_Type && type->sig.type;
}

#define KIND_MAX_DEPTH 16 /* kinds in kinds; a ring of them ends here, and is told by check_kind */

internal b32 holds(Lint *l, String8 kind, String8 brand, u32 depth) {
    SigNode *k = depth < KIND_MAX_DEPTH ? find_named(l, Sig_Kind, Str8Lit(""), kind) : 0;
    for (SigParam *p = k ? k->sig.params : 0; p; p = p->next)
        if (Str8Match(p->name, brand) || holds(l, p->name, brand, depth + 1))
            return b_true;
    return b_false;
}

b32 Kind_Holds(Lint *l, String8 kind, String8 brand) {
    return holds(l, kind, brand, 0);
}

internal u32 brand_count(Lint *l, String8 kind, u32 depth) {
    SigNode *k = depth < KIND_MAX_DEPTH ? find_named(l, Sig_Kind, Str8Lit(""), kind) : 0;
    u32 count = 0;
    for (SigParam *p = k ? k->sig.params : 0; p; p = p->next)
        count += brand_count(l, p->name, depth + 1);
    return k ? count : 1;
}

String8 Kind_GroupOf(Lint *l, String8 a, String8 b) {
    String8 best = { 0 };
    u32 best_count = 0;
    for (SigNode *n = l->sigs; n; n = n->next) {
        if (n->sig.kind != Sig_Kind || n->sig.error.size)
            continue;
        b32 has_a = Str8Match(n->sig.name, a) || Kind_Holds(l, n->sig.name, a);
        b32 has_b = Str8Match(n->sig.name, b) || Kind_Holds(l, n->sig.name, b);
        u32 count = brand_count(l, n->sig.name, 0);
        if (has_a && has_b && (!best.size || count < best_count)) {
            best = n->sig.name;
            best_count = count;
        }
    }
    return best;
}

String8 Kind_NameOf(Lint *l, CXType c) {
    String8 name = { 0 };
    for (;;) {
        c = clang_getUnqualifiedType(c);
        CXCursor decl = clang_getTypeDeclaration(c);
        b32 is_typedef = clang_getCursorKind(decl) == CXCursor_TypedefDecl;
        String8 here = without_struct(cx_string(l->arena, clang_getTypeSpelling(c)));
        if (Kind_FindType(l, here))
            return here;
        if (!is_typedef)
            /* a struct without a tag has only its typedef's name */
            return clang_Cursor_isAnonymous(decl) || has_substr(here, Str8Lit("(")) || !here.size ? name : here;
        name = here;
        c = clang_getTypedefDeclUnderlyingType(decl);
    }
}

/* the same, of what it points to if it is a pointer. How it is written may hide that
 * (a typedef, __typeof__): clang then says it only of the type underneath */
String8 Kind_NameBehind(Lint *l, CXType type) {
    if (!is_pointer(type))
        return Kind_NameOf(l, type);
    CXType to = clang_getPointeeType(type);
    if (to.kind == CXType_Invalid)
        to = clang_getPointeeType(clang_getCanonicalType(type));
    return to.kind == CXType_Invalid ? (String8){ 0 } : Kind_NameOf(l, to);
}

/* ---- types as they are written ---- */

internal void complain(Lint *l, SigNode *n, String8 what) {
    report_at(l, n->file, n->line, n->col, "kind", what);
}

internal String8 params_said(Arena *arena, SigParam *params) {
    String8List parts = { 0 };
    for (SigParam *p = params; p; p = p->next)
        if (!p->hidden)
            Str8ListPushF(arena, &parts, "(%s%.*s : %.*s)", p->makes ? "+" : "", Str8Expand(p->name),
                          Str8Expand(p->of));
    return parts.node_count ? Str8ListJoin(arena, &parts, Str8Lit(" ")) : Str8Lit("nothing");
}

b32 Kind_IsHeapPush(String8 name, int args) {
    return args == 2 && Str8Match(Str8Suffix(name, 4), Str8Lit("Push"));
}

SigParam *Kind_ParamAt(SigNode *type, u32 place) {
    SigParam *p = type ? type->sig.params : 0;
    for (; p; p = p->next) {
        if (p->hidden)
            continue;
        if (!place--)
            break;
    }
    return p;
}

internal b32 ends_with(Lint *l, String8 type, String8 param, u32 depth);

/* `param` in a field's type: where an own pointer points, or given on to a type that
 * ends it */
internal b32 field_ends(Lint *l, SigType *t, b32 own, String8 param, u32 depth) {
    b32 is_ptr = Kind_IsPtr(t);
    SigNode *head = Kind_FindType(l, Kind_HeadOf(t));
    u32 given = 0;
    for (SigType *in = t; in; in = in->inner) {
        given = in->kind == SigType_Ptr ? 0 : given + (in->kind == SigType_Arg);
        if (in->kind == SigType_Fn)
            return b_false;
    }
    for (; t; t = t->inner) {
        if (t->kind == SigType_Ptr) {
            is_ptr = b_false;
            continue;
        }
        if (t->kind != SigType_Arg)
            continue;
        if (is_ptr) { /* ptr 'r */
            if (own && Str8Match(t->name, param))
                return b_true;
            continue;
        }
        given--; /* the last one is the outermost */
        SigParam *p = Kind_ParamAt(head, given);
        if (Str8Match(t->name, param) && p && (own || p->makes) && ends_with(l, head->sig.name, p->name, depth + 1))
            return b_true;
    }
    return b_false;
}

internal b32 ends_with(Lint *l, String8 type, String8 param, u32 depth) {
    SigNode *t = Kind_FindType(l, type);
    for (SigParam *p = t ? t->sig.params : 0; p; p = p->next)
        if (p->makes && Str8Match(p->name, param))
            return b_true;
    for (SigNode *n = l->sigs; n && depth < 8; n = n->next)
        if (n->sig.kind == Sig_Field && !n->sig.error.size && Str8Match(n->sig.owner, type) &&
            field_ends(l, n->sig.type, n->sig.type->own, param, depth))
            return b_true;
    return b_false;
}

b32 Kind_Ends(Lint *l, String8 type, String8 param) {
    return ends_with(l, type, param, 0);
}

b32 Kind_FieldEnds(Lint *l, SigNode *field, String8 param) {
    return field_ends(l, field->sig.type, b_true, param, 0);
}

internal u32 count_params(SigParam *params) {
    u32 count = 0;
    for (SigParam *p = params; p; p = p->next)
        count += !p->hidden;
    return count;
}

/* a 'a has one kind all through an annotation */
internal void use_var(Lint *l, SigNode *n, VarKind **vars, String8 name, String8 kind) {
    for (VarKind *v = *vars; v; v = v->next) {
        if (!Str8Match(v->name, name))
            continue;
        /* a hash here and an object there: an object, which is both */
        if (Kind_Holds(l, v->kind, kind))
            v->kind = kind;
        if (!Str8Match(v->kind, kind) && !Kind_Holds(l, kind, v->kind))
            complain(l, n,
                     Str8F(l->arena, "%.*s is of kind %.*s here and of kind %.*s there", Str8Expand(name),
                           Str8Expand(v->kind), Str8Expand(kind)));
        return;
    }
    VarKind *v = PushStruct(l->arena, VarKind);
    v->name = name;
    v->kind = kind;
    v->next = *vars;
    *vars = v;
}

internal b32 is_brand_of(Lint *l, String8 brand, String8 kind) {
    return Str8Match(brand, Str8Lit("any")) || Str8Match(brand, kind) || Kind_Holds(l, kind, brand);
}

internal void check_arg(Lint *l, SigNode *n, VarKind **vars, SigParam *param, SigType *arg) {
    b32 is_var = Str8HasPrefix(arg->name, Str8Lit("'"));
    if (is_var)
        use_var(l, n, vars, arg->name, param->of);
    String8 brand = is_var ? arg->bound : arg->name;
    b32 is_static = Kind_IsRegion(param) && Str8Match(brand, Str8Lit("static"));
    if (brand.size && !is_static && !is_brand_of(l, brand, param->of))
        complain(l, n, Str8F(l->arena, "'%.*s' is no %.*s", Str8Expand(brand), Str8Expand(param->of)));
}

internal SigType *pointer_in(SigType *t);
internal NamedType *find_c_type(Lint *l, String8 name);

/* option is for what has a value that means none: a pointer has 0, and a newtype says it */
internal void check_option(Lint *l, SigNode *n, SigType *t) {
    if (pointer_in(t))
        return;
    while (t->kind == SigType_Const || t->kind == SigType_Arg)
        t = t->inner;
    SigNode *type = t->kind == SigType_Name ? Kind_FindType(l, without_struct(t->name)) : 0;
    NamedType *c = t->kind == SigType_Name ? find_c_type(l, without_struct(t->name)) : 0;
    b32 has_none = t->kind != SigType_Name || (type && type->sig.none.size) || (c && is_pointer(c->type));
    if (!has_none)
        complain(l, n,
                 Str8F(l->arena,
                       "'%.*s' has no value that means none: option is for a pointer, or a newtype with one: %s",
                       Str8Expand(t->name), "newtype N = u32 none -1"));
}

internal void check_type(Lint *l, SigNode *n, VarKind **vars, SigType *t) {
    if (!t)
        return;
    if (t->kind == SigType_Fn) {
        for (SigType *p = t->params; p; p = p->next)
            check_type(l, n, vars, p);
        check_type(l, n, vars, t->inner);
        return;
    }
    if (t->kind == SigType_Ptr || t->kind == SigType_Const || t->kind == SigType_Option) {
        if (t->kind == SigType_Option)
            check_option(l, n, t->inner);
        check_type(l, n, vars, t->inner);
        return;
    }

    if (t->kind == SigType_Arg && t->inner->kind == SigType_Ptr) { /* T ptr 'r */
        SigParam region = { .name = t->name, .of = Str8Lit("region") };
        check_arg(l, n, vars, &region, t);
        check_type(l, n, vars, t->inner);
        return;
    }

    /* Hash commit is (Hash) applied to commit: the last argument is outermost */
    u32 given = 0;
    SigType *head = t;
    for (; head->kind == SigType_Arg; head = head->inner)
        given++;
    if (head->kind == SigType_Var && !given) {
        use_var(l, n, vars, head->name, Str8Lit("type"));
        return;
    }
    if (head->kind != SigType_Name) {
        complain(l, n, Str8Lit("only a named type takes arguments"));
        return;
    }
    SigNode *type = Kind_FindType(l, without_struct(head->name));
    SigParam *params = type ? type->sig.params : 0;
    u32 taken = count_params(params);
    if (given != taken) {
        complain(l, n,
                 Str8F(l->arena, "'%.*s' takes %.*s, and is given %u%s", Str8Expand(head->name),
                       Str8Expand(params_said(l->arena, params)), given,
                       taken < given && !type ? " (no `type` for it)" : ""));
        return;
    }
    u32 at = given;
    for (SigType *arg = t; arg->kind == SigType_Arg; arg = arg->inner) {
        at--;
        check_arg(l, n, vars, Kind_ParamAt(type, at), arg);
    }
}

/* the pointer in T ptr 'r option, or 0 */
internal SigType *pointer_in(SigType *t) {
    while (t->kind == SigType_Option || t->kind == SigType_Const)
        t = t->inner;
    b32 is_ptr = t->kind == SigType_Ptr || (t->kind == SigType_Arg && t->inner->kind == SigType_Ptr);
    return is_ptr ? t : 0;
}

/* void * and a function */
internal b32 points_to_nothing(SigType *t) {
    return t->kind == SigType_Var || t->kind == SigType_Fn;
}

internal b32 has_var(VarKind *vars, String8 name, String8 kind) {
    for (VarKind *v = vars; v; v = v->next)
        if (Str8Match(v->name, name) && Str8Match(v->kind, kind))
            return b_true;
    return b_false;
}

/* `type View ('r : region) where 'r != scratch`: so is the 'r of each View that n is given */
internal void take_where(Lint *l, SigNode *n, SigType *t) {
    if (t->kind == SigType_Fn)
        return;
    u32 given = 0;
    SigType *head = t;
    for (; head->kind == SigType_Arg && head->inner->kind != SigType_Ptr; head = head->inner)
        given++;
    if (head->kind != SigType_Name) {
        if (head->inner)
            take_where(l, n, head->inner);
        return;
    }
    SigNode *type = Kind_FindType(l, without_struct(head->name));
    u32 at = given;
    for (SigType *arg = t; type && arg->kind == SigType_Arg; arg = arg->inner) {
        SigParam *param = Kind_ParamAt(type, --at);
        for (SigWhere *w = type->sig.where; w && param; w = w->next) {
            if (!Str8Match(w->left, param->name) || !Str8HasPrefix(arg->name, Str8Lit("'")))
                continue;
            SigWhere *is = PushStruct(l->arena, SigWhere);
            is->kind = Where_NotScratch;
            is->left = arg->name;
            is->next = n->sig.where;
            n->sig.where = is;
        }
    }
}

/* A result says where it lives. A region only the result has comes from
 * nowhere: it is a new scope if it is own, and else static. */
internal void check_signature(Lint *l, SigNode *n) {
    SigType *fn = n->sig.type;
    VarKind *vars = 0;
    for (SigType *p = fn->params; p; p = p->next)
        check_type(l, n, &vars, p);
    VarKind *of_params = vars;
    check_type(l, n, &vars, fn->inner);
    for (VarKind *v = vars; v != of_params; v = v->next)
        if (Str8Match(v->kind, Str8Lit("region")) && !fn->inner->own && !n->sig.unsafe)
            complain(l, n,
                     Str8F(l->arena, "nothing given lives in %.*s: write static, if it lasts", Str8Expand(v->name)));
    SigType *ptr = pointer_in(fn->inner);
    b32 has_any = b_false;
    for (VarKind *v = of_params; v; v = v->next)
        has_any |= Str8Match(v->kind, Str8Lit("region"));
    if (ptr && ptr->kind == SigType_Ptr && has_any)
        complain(l, n, Str8Lit("the result doesn't say where it points: ptr 'r, or ptr static"));
    for (SigWhere *w = n->sig.where; w; w = w->next) {
        b32 right_known = w->kind != Where_Apart || has_var(vars, w->right, Str8Lit("region"));
        b32 left_known = has_var(vars, w->left, Str8Lit("region"));
        /* 'a != scratch: no arena in what 'a is */
        left_known |= w->kind == Where_NotScratch && has_var(vars, w->left, Str8Lit("type"));
        if (!left_known || !right_known)
            complain(l, n, Str8Lit("where speaks of a region the type doesn't have"));
    }
    for (SigType *p = fn->params; p; p = p->next)
        take_where(l, n, p);
}

/* ---- declarations ---- */

internal NamedType *find_c_type(Lint *l, String8 name) {
    for (NamedType *t = l->types; t; t = t->next)
        if (Str8Match(without_struct(t->name), name))
            return t;
    return 0;
}

NamedType *Kind_CNumber(Lint *l, SigNode *type) {
    return type->sig.type ? find_c_type(l, type->sig.type->name) : 0;
}

/* what a newtype is made of, and isn't there; empty if all is */
internal String8 missing_c_type(Lint *l, SigNode *n) {
    for (SigType *t = n->sig.type; t; t = t->next)
        if (!Str8Match(t->name, Str8Lit("int")) && !find_c_type(l, t->name))
            return t->name;
    return (String8){ 0 };
}

internal void check_type_decl(Lint *l, SigNode *n) {
    for (SigParam *p = n->sig.params; p; p = p->next)
        if (!Kind_IsRegion(p) && !find_named(l, Sig_Kind, Str8Lit(""), p->of))
            complain(l, n, Str8F(l->arena, "there is no kind '%.*s'", Str8Expand(p->of)));
    for (SigWhere *w = n->sig.where; w; w = w->next) {
        b32 is_its = b_false;
        for (SigParam *p = n->sig.params; p; p = p->next)
            is_its |= Kind_IsRegion(p) && Str8Match(p->name, w->left);
        if (!is_its || w->kind != Where_NotScratch)
            complain(l, n, Str8Lit("of a type, where only says that a region of its own is != scratch"));
    }
    if (Kind_IsNumber(n))
        n->bound = !missing_c_type(l, n).size;
    else if (find_c_type(l, n->sig.name))
        n->bound = b_true;
    SigNode *other = Kind_FindType(l, n->sig.name);
    if (other && other != n && !Str8Match(other->text, n->text))
        complain(l, n,
                 Str8F(l->arena, "'%.*s' is declared otherwise at %.*s:%u", Str8Expand(n->sig.name),
                       Str8Expand(other->file), other->line));
}

internal void check_kind(Lint *l, SigNode *n) {
    if (Kind_Holds(l, n->sig.name, n->sig.name))
        complain(l, n, Str8F(l->arena, "'%.*s' is in itself", Str8Expand(n->sig.name)));
    SigNode *other = find_named(l, Sig_Kind, Str8Lit(""), n->sig.name);
    if (other && other != n && !Str8Match(other->text, n->text))
        complain(l, n,
                 Str8F(l->arena, "'%.*s' is declared otherwise at %.*s:%u", Str8Expand(n->sig.name),
                       Str8Expand(other->file), other->line));
}

/* the 'a in a field's type are its struct's */
internal void check_field_vars(Lint *l, SigNode *n, VarKind *vars) {
    if (find_sig(l, n->sig.owner))
        return; /* a function's local */
    SigNode *owner = Kind_FindType(l, n->sig.owner);
    for (VarKind *v = vars; v; v = v->next) {
        b32 known = b_false;
        for (SigParam *p = owner ? owner->sig.params : 0; p; p = p->next)
            known |= Str8Match(p->name, v->name) && (Str8Match(p->of, v->kind) || Kind_Holds(l, v->kind, p->of));
        if (!known)
            complain(l, n,
                     Str8F(l->arena, "'%.*s' takes no (%.*s : %.*s)", Str8Expand(n->sig.owner), Str8Expand(v->name),
                           Str8Expand(v->kind)));
    }
}

/* ---- structs: every field with a brand in it has a type ---- */

/* the first type with a brand that c is made of: Hash, for Hash *[4] */
internal SigNode *branded_in(Lint *l, CXType c) {
    for (;;) {
        CXType plain = clang_getCanonicalType(c);
        if (plain.kind == CXType_Pointer) {
            c = clang_getPointeeType(c.kind == CXType_Pointer ? c : plain);
        } else if (clang_getArrayElementType(plain).kind != CXType_Invalid) {
            CXType element = clang_getArrayElementType(c);
            c = element.kind != CXType_Invalid ? element : clang_getArrayElementType(plain);
        } else {
            break;
        }
    }
    SigNode *type = Kind_FindType(l, Kind_NameOf(l, c));
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        if (!Kind_IsRegion(p) && !p->hidden)
            return type;
    return 0;
}

b32 Kind_LivesSomewhere(Lint *l, CXType c) {
    CXType plain = clang_getCanonicalType(c);
    CXType element = clang_getArrayElementType(plain);
    if (element.kind != CXType_Invalid)
        return Kind_LivesSomewhere(l, element);
    if (plain.kind == CXType_Pointer) {
        CXType to = clang_getCanonicalType(clang_getPointeeType(plain));
        return to.kind != CXType_Void && to.kind != CXType_FunctionProto && to.kind != CXType_FunctionNoProto;
    }
    SigNode *type = Kind_FindType(l, Kind_NameOf(l, c));
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        if (Kind_IsRegion(p))
            return b_true;
    return b_false;
}

internal b32 takes_region(SigNode *type) {
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        if (Kind_IsRegion(p))
            return b_true;
    return b_false;
}

typedef struct {
    Lint *l;
    String8 owner;
    b32 wanted;  /* a field left out is told */
    b32 derived; /* made by Slice: its fields' types follow from its own */
} FieldWalk;

internal b32 takes_all_of(SigNode *type, SigNode *element) {
    for (SigParam *e = element->sig.params; e; e = e->next) {
        b32 there = Kind_IsRegion(e) || e->hidden;
        for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
            there |= Str8Match(p->name, e->name) && Str8Match(p->of, e->of);
        if (!there)
            return b_false;
    }
    return b_true;
}

typedef struct {
    String8 name;
    b32 found;
} FieldName;

internal enum CXVisitorResult look_name(CXCursor field, CXClientData data) {
    FieldName *is = data;
    ArenaTemp t = ScratchGet(0, 0);
    is->found |= Str8Match(cx_string(t.arena, clang_getCursorSpelling(field)), is->name);
    ScratchRelease(t);
    return CXVisit_Continue;
}

internal b32 has_field(CXCursor record, String8 name) {
    FieldName is = { .name = name };
    clang_Type_visitFields(clang_getCursorType(record), look_name, &is);
    return is.found;
}

internal enum CXVisitorResult look_field(CXCursor field, CXClientData data) {
    FieldWalk *w = data;
    Lint *l = w->l;
    CXType type = clang_getCursorType(field);
    String8 name = cx_string(l->arena, clang_getCursorSpelling(field));
    b32 found = b_false;
    for (SigNode *n = l->sigs; n; n = n->next) {
        b32 is_it = n->sig.kind == Sig_Field && !n->sig.error.size && Str8Match(n->sig.owner, w->owner) &&
                    Str8Match(n->sig.name, name);
        if (!is_it)
            continue;
        found = b_true;
        n->bound = b_true;
        if (n->sig.under.size && !has_field(clang_getCursorSemanticParent(field), n->sig.under))
            complain(
                l, n,
                Str8F(l->arena, "'%.*s' has no '%.*s' to be under", Str8Expand(w->owner), Str8Expand(n->sig.under)));
        if (!matches(l, n->sig.type, type, b_true))
            report_at(l, n->file, n->line, n->col, "signature",
                      Str8F(l->arena, "not the C type of '%.*s.%.*s', which is: %.*s", Str8Expand(w->owner),
                            Str8Expand(name), Str8Expand(type_said(l->arena, type, b_false))));
    }
    SigNode *branded = found || !w->wanted ? 0 : branded_in(l, type);
    b32 lives = !found && w->wanted && Kind_LivesSomewhere(l, type);
    if (lives && w->derived && !takes_region(Kind_FindType(l, w->owner)))
        report(l, field, "kind",
               Str8F(l->arena, "'%.*s' must say where it lives: type %.*s ('r : region)", Str8Expand(w->owner),
                     Str8Expand(w->owner)));
    if (lives && !branded && !w->derived)
        report(l, field, "kind",
               Str8F(l->arena, "'%.*s.%.*s' has no type, and must say where it points: 'r, or static",
                     Str8Expand(w->owner), Str8Expand(name)));
    if (!branded)
        return CXVisit_Continue;
    String8 params = params_said(l->arena, branded->sig.params);
    if (!w->derived)
        report(l, field, "kind",
               Str8F(l->arena, "'%.*s.%.*s' has no type, and '%.*s' takes %.*s", Str8Expand(w->owner), Str8Expand(name),
                     Str8Expand(branded->sig.name), Str8Expand(params)));
    else if (!takes_all_of(Kind_FindType(l, w->owner), branded))
        report(l, field, "kind",
               Str8F(l->arena, "'%.*s' holds '%.*s' and must take what that does: type %.*s %.*s", Str8Expand(w->owner),
                     Str8Expand(branded->sig.name), Str8Expand(w->owner), Str8Expand(params)));
    return CXVisit_Continue;
}

internal void check_struct(Lint *l, NamedType *t) {
    CXType plain = clang_getCanonicalType(t->type);
    String8 name = without_struct(t->name);
    if (plain.kind != CXType_Record || !name.size)
        return;
    SourceFile *file = place_of(l, clang_getCursorLocation(t->at)).file;
    if (!file)
        return;
    /* a second name of a struct is no second struct */
    if (!Str8Match(Kind_NameOf(l, t->type), name) || !first_time(l->arena, &l->structs, name))
        return;
    CXSourceLocation inside = clang_getCursorLocation(clang_getTypeDeclaration(plain));
    FieldWalk w = { .l = l, .owner = name };
    /* what is declared in unsafe is for unsafe */
    w.wanted = (file->opted || file->beside || file->library) &&
               !is_unsafe(file, place_of(l, clang_getCursorLocation(t->at)).line);
    w.derived = !file->library && spelled_in_library(l, inside);
    clang_Type_visitFields(plain, look_field, &w);
}

SigNode *Kind_FindConst(Lint *l, String8 name) {
    return find_named(l, Sig_Const, Str8Lit(""), name);
}

/* enum { Obj_Commit, ... } ObjKind, where ObjKind takes a brand: each constant
 * says which it is */
internal enum CXChildVisitResult look_constant(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    Lint *l = data;
    if (clang_getCursorKind(c) != CXCursor_EnumConstantDecl)
        return CXChildVisit_Continue;
    String8 name = cx_string(l->arena, clang_getCursorSpelling(c));
    CXType type = clang_getCursorType(clang_getCursorSemanticParent(c));
    SigNode *n = Kind_FindConst(l, name);
    if (!n)
        report(l, c, "kind", Str8F(l->arena, "'%.*s' has no type, and its enum takes a brand", Str8Expand(name)));
    else if (!matches(l, n->sig.type, type, b_true))
        report_at(l, n->file, n->line, n->col, "signature",
                  Str8F(l->arena, "not the C type of '%.*s', which is: %.*s", Str8Expand(name),
                        Str8Expand(type_said(l->arena, type, b_false))));
    if (n)
        n->bound = b_true;
    return CXChildVisit_Continue;
}

internal void check_enum(Lint *l, NamedType *t) {
    CXType plain = clang_getCanonicalType(t->type);
    SigNode *type = plain.kind == CXType_Enum ? Kind_FindType(l, t->name) : 0;
    b32 takes_brand = b_false;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        takes_brand |= !Kind_IsRegion(p);
    if (takes_brand)
        clang_visitChildren(clang_getTypeDeclaration(plain), look_constant, l);
}

/* Index.nodes : Node ptr 'r by Ix node */
internal void check_by(Lint *l, SigNode *n, VarKind **vars) {
    check_type(l, n, vars, n->sig.by);
    SigType *head = n->sig.by;
    while (head->kind == SigType_Arg)
        head = head->inner;
    SigNode *number = head->kind == SigType_Name ? Kind_FindType(l, head->name) : 0;
    if (!number || !Kind_IsNumber(number))
        complain(l, n, Str8Lit("by: a newtype, the number the table is indexed by"));
    if (!pointer_in(n->sig.type))
        complain(l, n,
                 Str8F(l->arena, "'%.*s.%.*s' is no table: nothing to index", Str8Expand(n->sig.owner),
                       Str8Expand(n->sig.name)));
}

void Kind_Check(Lint *l) {
    for (SigNode *n = l->sigs; n; n = n->next) {
        if (n->sig.error.size)
            continue;
        VarKind *vars = 0;
        if (n->sig.kind == Sig_Type)
            check_type_decl(l, n);
        else if (n->sig.kind == Sig_Kind)
            check_kind(l, n);
        else if (n->sig.kind == Sig_Val)
            check_signature(l, n);
        else if (n->sig.kind == Sig_Field || n->sig.kind == Sig_Const)
            check_type(l, n, &vars, n->sig.type);
        if (n->sig.kind != Sig_Field)
            continue;
        if (n->sig.by)
            check_by(l, n, &vars);
        check_field_vars(l, n, vars);
        SigType *ptr = pointer_in(n->sig.type);
        b32 is_struct = !find_sig(l, n->sig.owner);
        if (ptr && ptr->kind == SigType_Ptr && is_struct && !points_to_nothing(ptr->inner))
            complain(l, n,
                     Str8F(l->arena, "'%.*s.%.*s' doesn't say where it points: ptr 'r, or ptr static",
                           Str8Expand(n->sig.owner), Str8Expand(n->sig.name)));
    }
    for (NamedType *t = l->types; t; t = t->next)
        check_struct(l, t);
    for (NamedType *t = l->types; t; t = t->next)
        check_enum(l, t);
}

void Kind_CheckUnused(Lint *l) {
    for (SigNode *n = l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Field && is_of_nothing(l, n))
            complain(l, n, Str8F(l->arena, "'%.*s' has no '%.*s'", Str8Expand(n->sig.owner), Str8Expand(n->sig.name)));
    /* a struct that is only named here (struct RuleCache *rules;) was met in a field */
    for (SigNode *n = l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Type && is_of_nothing(l, n))
            complain(l, n,
                     Str8F(l->arena, "there is no C type '%.*s'",
                           Str8Expand(Kind_IsNumber(n) ? missing_c_type(l, n) : n->sig.name)));
    for (SigNode *n = l->sigs; n; n = n->next)
        if (n->sig.kind == Sig_Const && is_of_nothing(l, n))
            complain(
                l, n,
                Str8F(l->arena,
                      "'%.*s' is no function (that would have a '->'), and no constant of an enum that takes a brand",
                      Str8Expand(n->sig.name)));
}
