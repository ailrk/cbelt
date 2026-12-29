/*
 * Follows each way through a function (own.h).
 *
 * For each local variable that owns something, what may be true of it here:
 * it holds it, it has given it up, or it never had it. Where two ways meet,
 * both are possible. A loop is walked until nothing new becomes possible, and
 * only then is anything said.
 *
 * Something owned is made by a call whose result is `own`, and given up by
 * going to a parameter that is `own`, to another variable, to a field that is
 * `own`, or out by return.
 *
 * A struct with fields that are own is owned field by field: o.arena, or
 * ix->node_arena and ix->edge_arena. In a struct somebody else owns (a
 * parameter's, say) each such field is taken to be held when the function begins,
 * and must be when it ends.
 *
 * What is on the heap is owned by one variable or field. A `heap type` is so itself, besides
 * its fields: n, and n->next.
 */
#include "own.h"
#include "kind.h"
#include "lint.h"
#include <cbelt.h>
#include "names.h"
#include <string.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#define OWN_MAX  128 /* places that own something, in one function */
#define VIEW_MAX 256 /* variables that point somewhere */
#define LOCK_MAX 16  /* locks one function takes */
#define LINK_MAX 128 /* "if this isn't 0, that isn't"; more are not followed */
#define PTR_MAX  192 /* pointers of which it matters whether they are 0; more are not followed */

enum {
    View_Good = 1 << 0,
    View_Dead = 1 << 1, /* what it points to is gone */
};

/* a variable, and all it may point into */
typedef struct {
    CXCursor decl;
    String8 name;
    OriginSet *origins;
    b32 is_arena; /* a pointer to one */
    b32 has_own;  /* to a struct with fields that are own */
    String8 type; /* what it points to, or is */
} View;

enum {
    Own_Never = 1 << 0,
    Own_Held = 1 << 1,
    Own_Gone = 1 << 2,
    Own_AsBefore = 1 << 3, /* not touched yet: as it was when the function began */
};

/* a lock, by how it is written: r.packs.lock, for &r->packs.lock */
typedef struct {
    String8 path;
    u32 line;
    b32 is_callers; /* it was held when the function began */
} Lock;

typedef struct {
    CXCursor decl;
    String8 path;      /* in it, the field that owns: node_arena. Empty: itself */
    String8 name;      /* as it is written: ix->node_arena */
    u32 depth;         /* of the block it is in */
    b32 is_heap;       /* HeapNew made it, here */
    b32 is_lent;       /* the struct is somebody else's, and is to be left as it was */
    b32 is_option;     /* there may be nothing in it */
    u8 before;         /* Own_AsBefore: what that is */
    OriginSet *scopes; /* that end when it is given up */
    OriginSet *put;    /* a field: scopes of what was put in it */
} Owner;

/* does it point to something? A variable, or a field: p, r->packs.w */
enum {
    Ptr_There = 1 << 0,
    Ptr_None = 1 << 1, /* it is 0 */
    Ptr_AsBefore = 1 << 2,
};
typedef struct {
    CXCursor decl;
    String8 path;
    u8 before; /* by its signature */
} Pointer;

/* where something owned may be: a variable, or a field in it */
typedef struct {
    CXCursor decl; /* null: it can't be followed */
    String8 path;
    String8 name;
    SigNode *field; /* the last field's signature, if there is one */
} Spot;

/* a variable that looks at what a field owns: w = r->packs.w */
typedef struct Loan Loan;
struct Loan {
    Loan *next;
    CXCursor decl;
    Spot of;
};

/* a variable, and how deep the block is that it is in */
typedef struct Declared Declared;
struct Declared {
    Declared *next;
    CXCursor decl;
    u32 depth;
};

/* After `n = p ? p->count : 0`: if n isn't 0, p isn't either. Both are local variables, and
 * nobody has the address of either */
typedef struct {
    CXCursor from;
    u32 to; /* a pointer, by its place in pointers */
} Link;

/* a local variable whose address was taken: it may change without being named */
typedef struct Exposed Exposed;
struct Exposed {
    Exposed *next;
    CXCursor decl;
};

/* what may be true at one place */
typedef struct {
    b32 reached;
    u8 of[OWN_MAX];    /* Own_..., by owner */
    u8 view[VIEW_MAX]; /* View_..., by view */
    /* by view: where what is in it now may point, if that is plain to see. 0: anywhere it
     * ever does */
    OriginSet *from[VIEW_MAX];
    u8 ptr[PTR_MAX];   /* Ptr_There, Ptr_None or both, by pointer */
    u8 link[LINK_MAX]; /* does it hold here? by link */
    u8 lock[LOCK_MAX]; /* Own_Held, Own_Never, Own_AsBefore, by lock */
} State;

/* where break and continue go */
typedef struct Loop Loop;
struct Loop {
    Loop *outer;
    u32 depth;
    b32 is_switch;
    State at_break, at_continue;
};

typedef struct {
    Lint *l;
    BrandFacts *facts;
    View *views;
    u32 view_count;
    CXCursor function;
    String8 name;
    SigNode *sig;
    Pointer pointers[PTR_MAX];
    u32 pointer_count;
    Link links[LINK_MAX];
    u32 link_count;
    Exposed *exposed;
    Owner owners[OWN_MAX];
    u32 owner_count;
    Lock locks[LOCK_MAX];
    u32 lock_count;
    Declared *declared;
    Loan *loans; /* the last first */
    u32 depth;
    b32 has_none; /* there is a newtype with one */
    b32 quiet;    /* a loop's first rounds: not all is known yet */
    Loop *loop;
    State now;
} Walk;

typedef struct {
    CXCursor *v;
    u32 count, cap;
    Arena *arena;
} CursorList;

/* a newtype with a none, and whether this one may be it. No type: it is no such number */
typedef struct {
    SigNode *type;
    u64 none, mask; /* as many bits as it has in C */
    b32 is_signed;
    b32 is_option;
    b32 is_said; /* by a signature, not by what is put there */
} Num;

internal void statement(Walk *w, CXCursor c);
internal void expression(Walk *w, CXCursor c);
internal void part(Walk *w, CXCursor c);
internal void look_at_way(Walk *w, CXCursor c);
internal void look_at_deref(Walk *w, CXCursor c, enum CXCursorKind k);
internal void refine(Walk *w, CXCursor condition, b32 is_true);
internal void set_pointer(Walk *w, Spot s, u8 is);
internal void follow_links(Walk *w, CXCursor decl);
internal u8 null_of(Walk *w, CXCursor c);
internal void refine_owner(Walk *w, CXCursor condition, b32 is_true);
internal Num num_from_sig(Walk *w, SigType *t);
internal Num num_from_type(Walk *w, Ty *t);
internal b32 is_none_written(CXCursor c, Num n);
internal SigType *behind_pointer(SigType *t);
internal void look_at_none(Walk *w, CXCursor c, Num of, String8 wants);
internal void look_at_list(Walk *w, CXCursor list);
internal Ty *type_of_variable(Walk *w, CXCursor decl);

/* ---- the tree ---- */

internal enum CXChildVisitResult push_cursor(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    CursorList *list = data;
    if (list->count == list->cap) {
        u32 cap = list->cap ? list->cap * 2 : 8;
        CXCursor *v = PushArrayNoZero(list->arena, CXCursor, cap);
        if (list->count)
            MemCopy(v, list->v, sizeof(CXCursor) * list->count);
        list->v = v;
        list->cap = cap;
    }
    list->v[list->count++] = c;
    return CXChildVisit_Continue;
}

internal CursorList parts_of(Walk *w, CXCursor c) {
    CursorList list = { .arena = w->l->arena };
    clang_visitChildren(c, push_cursor, &list);
    return list;
}

internal u32 offset_of(CXSourceLocation loc) {
    unsigned offset = 0;
    clang_getFileLocation(loc, 0, 0, 0, &offset);
    return offset;
}

/* ---- states ---- */

internal void merge(State *into, State const *from) {
    if (!from->reached)
        return;
    if (!into->reached) {
        *into = *from; /* what is known of a way that isn't gone is no matter */
        return;
    }
    for (u32 i = 0; i < OWN_MAX; i++)
        into->of[i] |= from->of[i];
    for (u32 i = 0; i < VIEW_MAX; i++) {
        into->view[i] |= from->view[i];
        if (into->from[i] != from->from[i])
            into->from[i] = 0;
    }
    for (u32 i = 0; i < LOCK_MAX; i++)
        into->lock[i] |= from->lock[i];
    for (u32 i = 0; i < PTR_MAX; i++)
        into->ptr[i] |= from->ptr[i];
    for (u32 i = 0; i < LINK_MAX; i++)
        into->link[i] &= from->link[i];
}

internal b32 same_state(State const *a, State const *b) {
    return a->reached == b->reached && MemMatch(a->of, b->of, sizeof(a->of)) &&
           MemMatch(a->view, b->view, sizeof(a->view)) && MemMatch(a->from, b->from, sizeof(a->from)) &&
           MemMatch(a->lock, b->lock, sizeof(a->lock)) && MemMatch(a->ptr, b->ptr, sizeof(a->ptr)) &&
           MemMatch(a->link, b->link, sizeof(a->link));
}

internal void say_rule(Walk *w, CXSourceLocation at, char const *rule, String8 what) {
    Place p = place_of(w->l, at);
    b32 is_ours = p.file && p.file->opted && !is_unsafe(p.file, p.line);
    if (w->now.reached && !w->quiet && is_ours)
        report_at(w->l, p.file->name, p.line, p.col, rule, what);
}

internal void say_at(Walk *w, CXSourceLocation at, String8 what) {
    say_rule(w, at, "own", what);
}

internal void say(Walk *w, CXCursor at, String8 what) {
    say_at(w, clang_getCursorLocation(at), what);
}

/* a block's closing brace */
internal CXSourceLocation brace_of(Walk *w, CXCursor block) {
    CXFile file = 0;
    unsigned offset = 0;
    clang_getFileLocation(clang_getRangeEnd(clang_getCursorExtent(block)), &file, 0, 0, &offset);
    return clang_getLocationForOffset(w->l->tu, file, offset ? offset - 1 : 0);
}

internal b32 is_local(CXCursor decl) {
    enum CXCursorKind k = clang_getCursorKind(decl);
    CXCursor parent = clang_getCursorSemanticParent(decl);
    b32 is_static = clang_Cursor_getStorageClass(decl) == CX_SC_Static;
    return k == CXCursor_ParmDecl ||
           (k == CXCursor_VarDecl && clang_getCursorKind(parent) == CXCursor_FunctionDecl && !is_static);
}

/* ---- places that own ---- */

/* one path in another, or the same. Empty: all of the variable */
internal b32 path_within(String8 path, String8 outer) {
    return !outer.size || Path_IsIn(path, outer);
}

internal Spot spot_of(Walk *w, CXCursor c) {
    Arena *arena = w->l->arena;
    Spot none = { .decl = clang_getNullCursor() };
    c = strip(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_DeclRefExpr) {
        CXCursor to = clang_getCursorReferenced(c);
        return is_local(to) ? (Spot){ .decl = to, .name = cx_string(arena, clang_getCursorSpelling(to)) } : none;
    }
    if (k == CXCursor_UnaryOperator && in.count == 1) { /* &x, *x: the same place */
        enum CXUnaryOperatorKind op = clang_getCursorUnaryOperatorKind(c);
        return op == CXUnaryOperator_AddrOf || op == CXUnaryOperator_Deref ? spot_of(w, in.v[0]) : none;
    }
    if (k != CXCursor_MemberRefExpr || !in.count)
        return none;
    Spot s = spot_of(w, in.v[0]);
    CXCursor field = clang_getCursorReferenced(c);
    String8 part = cx_string(arena, clang_getCursorSpelling(field));
    String8 owner = Kind_NameOf(w->l, clang_getCursorType(clang_getCursorSemanticParent(field)));
    b32 is_arrow = is_pointer(clang_getCursorType(in.v[0]));
    s.path = s.path.size ? Str8Cat3(arena, s.path, Str8Lit("."), part) : part;
    s.name = Str8Cat3(arena, s.name, is_arrow ? Str8Lit("->") : Str8Lit("."), part);
    s.field = Kind_FindField(w->l, owner, part);
    return s;
}

/* a struct that, when it is owned, is itself on the heap: `heap type`. Its own memory is
 * one more thing to give up, after what its fields own */
internal b32 is_heap_type(Walk *w, String8 name) {
    SigNode *type = name.size ? Kind_FindType(w->l, name) : 0;
    return type && type->sig.on_heap;
}

internal b32 is_spot(Spot s) {
    return !clang_Cursor_isNull(s.decl);
}

/* the fields of a type that are own; a struct in it that has such fields, by them */
typedef struct {
    String8 v[16];
    b32 is_option[16];
    u32 count;
} OwnFields;

internal void own_fields(Walk *w, String8 type, String8 prefix, OwnFields *out) {
    Arena *arena = w->l->arena;
    for (SigNode *n = w->l->sigs; type.size && n; n = n->next) {
        if (n->sig.kind != Sig_Field || n->sig.error.size || !Str8Match(n->sig.owner, type) || !Kind_IsOwn(n))
            continue;
        String8 path = prefix.size ? Str8Cat3(arena, prefix, Str8Lit("."), n->sig.name) : n->sig.name;
        u32 before = out->count;
        if (!Kind_IsPtr(n->sig.type))
            own_fields(w, Kind_HeadOf(n->sig.type), path, out);
        if (out->count != before || out->count == ArrayCount(out->v))
            continue;
        out->is_option[out->count] = n->sig.type->kind == SigType_Option;
        out->v[out->count++] = path;
    }
}

/* the type at a place, without its pointer */
internal String8 type_at_spot(Walk *w, Spot s) {
    if (s.path.size)
        return s.field && !Kind_IsPtr(s.field->sig.type) ? Kind_HeadOf(s.field->sig.type) : (String8){ 0 };
    CXType c = clang_getCursorType(s.decl);
    return Kind_NameBehind(w->l, c);
}

internal u8 own_now(Walk *w, Owner *o) {
    u8 is = w->now.of[o - w->owners];
    return is & Own_AsBefore ? (u8)((is & ~Own_AsBefore) | o->before) : is;
}

internal void set_now(Walk *w, Owner *o, u8 is) {
    w->now.of[o - w->owners] = is;
}

internal b32 is_at(Owner *o, Spot s) {
    return clang_equalCursors(o->decl, s.decl) && path_within(o->path, s.path);
}

internal u32 count_at(Walk *w, Spot s) {
    u32 count = 0;
    for (u32 i = 0; i < w->owner_count; i++)
        count += is_at(&w->owners[i], s) != 0;
    return count;
}

internal u32 depth_of(Walk *w, CXCursor decl) {
    for (Declared *d = w->declared; d; d = d->next)
        if (clang_equalCursors(d->decl, decl))
            return d->depth;
    return 1; /* a parameter */
}

/* Where a thing of this type lies, and what it owns: that ends with it. What else it
 * points to doesn't. Of a type that says nothing of what it owns, it may be all.
 * field: it is only this field of it that ends */
internal void ends_in(Walk *w, Ty *t, SigNode *field, OriginSet **set) {
    Arena *arena = w->l->arena;
    t = Solve_Known(t);
    if (t->kind == Ty_Ptr) {
        for (OriginSet *o = t->region && !field ? Region_Origins(arena, t->region) : 0; o; o = o->next)
            Region_Add(arena, set, o->origin);
        ends_in(w, t->inner, field, set);
        return;
    }
    if (t->kind != Ty_Named)
        return;
    SigNode *type = Kind_FindType(w->l, t->name);
    b32 says = b_false;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next)
        says |= Kind_IsRegion(p) && (field ? Kind_FieldEnds(w->l, field, p->name) : Kind_Ends(w->l, t->name, p->name));
    u32 at = 0;
    for (BrandList *b = t->brands; b; b = b->next, at++) {
        SigParam *p = Kind_ParamAt(type, at);
        b32 ends = !says || !p || (field ? Kind_FieldEnds(w->l, field, p->name) : Kind_Ends(w->l, t->name, p->name));
        for (OriginSet *o = b->region && ends ? Region_Origins(arena, b->region) : 0; o; o = o->next)
            Region_Add(arena, set, o->origin);
    }
}

/* the places that end when what is at s does */
internal OriginSet *ends_of(Walk *w, Spot s) {
    OriginSet *set = 0;
    b32 is_deep = Str8FindByte(s.path, '.') != STR8_NOT_FOUND;
    for (Variable *v = w->facts->variables; v; v = v->next) {
        if (!clang_equalCursors(v->decl, clang_getCanonicalCursor(s.decl)))
            continue;
        if (is_deep) /* a field in a field: any of them */
            Solve_OriginsIn(w->facts->solver, v->type, &set);
        else
            ends_in(w, v->type, s.path.size ? s.field : 0, &set);
    }
    return set;
}

internal CXCursor strip_casts(CXCursor c) {
    for (c = strip(c); clang_getCursorKind(c) == CXCursor_CStyleCastExpr;) {
        Children in = children_of(c);
        if (!in.count || in.count > ArrayCount(in.v))
            return c;
        c = strip(in.v[in.count - 1]);
    }
    return c;
}

/* Is what is in the variable new, so that its fields own nothing yet? A struct of
 * the function's own is, and one it has just made room for */
internal b32 is_new(Walk *w, CXCursor decl) {
    if (clang_getCursorKind(decl) == CXCursor_ParmDecl)
        return b_false;
    CXCursor init = clang_Cursor_getVarDeclInitializer(decl);
    if (clang_Cursor_isNull(init))
        return !is_pointer(clang_getCursorType(decl));
    init = strip_casts(init);
    enum CXCursorKind k = clang_getCursorKind(init);
    return k == CXCursor_InitListExpr || k == CXCursor_CompoundLiteralExpr ||
           (k == CXCursor_CallExpr &&
            Str8HasPrefix(cx_string(w->l->arena, clang_getCursorSpelling(init)), Str8Lit("ArenaPush"))) ||
           (k == CXCursor_CallExpr &&
            Str8Match(cx_string(w->l->arena, clang_getCursorSpelling(init)), Str8Lit("CbeltHeapNew")));
}

/* one place more to follow. 0: there are too many, which is told */
internal Owner *add_owner(Walk *w, Spot s, String8 path, b32 is_option) {
    Arena *arena = w->l->arena;
    if (w->owner_count == OWN_MAX) {
        say(w, s.decl, Str8F(arena, "more than %d places that own something, too many to follow", OWN_MAX));
        return 0;
    }
    Owner *o = &w->owners[w->owner_count++];
    o->decl = s.decl;
    o->path = path;
    b32 is_arrow = is_pointer(clang_getCursorType(s.decl));
    o->name = cx_string(arena, clang_getCursorSpelling(s.decl));
    if (path.size)
        o->name = Str8Cat3(arena, o->name, is_arrow ? Str8Lit("->") : Str8Lit("."), path);
    o->depth = depth_of(w, s.decl);
    o->is_option = is_option;
    o->is_lent = !is_new(w, s.decl);
    o->before = !o->is_lent ? Own_Never : is_option ? Own_Held | Own_Never : Own_Held;
    o->scopes = ends_of(w, s);
    return o;
}

/* The owners at a place, made if they aren't there: the fields that are own, or
 * the place itself. Is there any? A variable owns because something own is put in
 * it, and a field because it says so */
internal b32 owners_at(Walk *w, Spot s) {
    if (!is_spot(s))
        return b_false;
    OwnFields fields = { 0 };
    own_fields(w, type_at_spot(w, s), s.path, &fields);
    b32 is_made = count_at(w, s) != 0;
    for (u32 i = 0; i < fields.count; i++) {
        Spot field = { .decl = s.decl, .path = fields.v[i] };
        if (!count_at(w, field))
            is_made |= add_owner(w, s, fields.v[i], fields.is_option[i]) != 0;
    }
    b32 has_self = b_false;
    for (u32 i = 0; i < w->owner_count; i++)
        has_self |= is_at(&w->owners[i], s) && w->owners[i].path.size == s.path.size;
    b32 is_heap = !s.path.size && is_heap_type(w, type_at_spot(w, s)) && is_pointer(clang_getCursorType(s.decl));
    if (is_heap && !has_self)
        is_made |= add_owner(w, s, s.path, b_false) != 0;
    if (!is_made && !fields.count && s.path.size && Kind_IsOwn(s.field))
        is_made = add_owner(w, s, s.path, s.field->sig.type->kind == SigType_Option) != 0;
    return is_made;
}

/* All of the variable is the function's own. It is one owner, if none of its fields
 * is */
internal b32 owners_in(Walk *w, CXCursor decl) {
    Spot s = { .decl = decl };
    if (!owners_at(w, s) && !add_owner(w, s, (String8){ 0 }, b_false))
        return b_false;
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (!is_at(o, s) || !o->is_lent)
            continue;
        o->is_lent = b_false;
        o->before = Own_Never;
    }
    return b_true;
}

/* All that is at the place is the same: then it is told of as one. A field that may be
 * empty goes with the rest, unless it is still there and they are not */
internal b32 is_uniform(Walk *w, Spot s) {
    u8 all = 0, optional = 0;
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (!is_at(o, s))
            continue;
        u8 is = own_now(w, o);
        if (o->is_option && o->path.size > s.path.size) {
            optional |= is;
            continue;
        }
        if (all && is != all)
            return b_false;
        all = is;
    }
    if (!all) /* there are only such */
        return !(optional & Own_Held) || !(optional & Own_Gone);
    return all & Own_Held ? !(optional & Own_Gone) : !(optional & Own_Held);
}

/* ---- what points where ---- */

internal View *view_of(Walk *w, CXCursor decl) {
    decl = clang_getCanonicalCursor(decl);
    for (u32 i = 0; i < w->view_count; i++)
        if (clang_equalCursors(w->views[i].decl, decl))
            return &w->views[i];
    return 0;
}

/* Where `value` may point: a variable, or a field of one that says where it points. It is
 * no more than the variable itself may. 0: that isn't plain to see */
internal OriginSet *origins_now(Walk *w, CXCursor value) {
    CXCursor c = strip_casts(value);
    enum CXCursorKind k = clang_getCursorKind(c);
    Spot s = k == CXCursor_DeclRefExpr || k == CXCursor_MemberRefExpr ? spot_of(w, c) : (Spot){ 0 };
    if (!is_spot(s) || (k == CXCursor_MemberRefExpr && !s.field))
        return 0;
    View *v = view_of(w, s.decl);
    if (!v)
        return 0;
    OriginSet *now = w->now.from[v - w->views];
    return now ? now : v->origins;
}

/* something new is in it */
internal void revive(Walk *w, CXCursor decl, OriginSet *from) {
    View *v = view_of(w, decl);
    if (!v)
        return;
    w->now.view[v - w->views] = View_Good;
    w->now.from[v - w->views] = from;
}

/* Something of somebody else's struct is given up, one of the things in its 'r. The
 * struct outlasts that (has_own), and so does what is in memory of its own made
 * here: that is not what is given up, though it may point into 'r, too. is_same: it may be
 * the very thing that is given up */
internal b32 outlasts_field(View *view, OriginSet *origins, OriginSet *gone, b32 is_same) {
    if (view->has_own)
        return !is_same;
    for (OriginSet *o = origins; o; o = o->next)
        if (o->origin->kind == Origin_Scope && o->origin->fresh && !Region_Has(gone, o->origin))
            return b_true;
    return b_false;
}

/* is_said: the function has a signature. Without, where its parameters point is not
 * known, nor what of it ends */
internal b32 dies(View *view, OriginSet *now, OriginSet *gone, b32 kept, b32 is_said, b32 is_same) {
    OriginSet *origins = now ? now : view->origins;
    if (!is_said && view->has_own)
        return b_false; /* what it points to, and what was put in it, are not told apart */
    b32 outlasts = !is_said || outlasts_field(view, origins, gone, is_same);
    for (OriginSet *g = gone; g; g = g->next) {
        b32 ends = g->origin->kind == Origin_Scope || (g->origin->kind == Origin_Param && !outlasts);
        for (OriginSet *o = origins; ends && o; o = o->next)
            if (Region_DiesWith(o->origin, g->origin, kept))
                return b_true;
    }
    return b_false;
}

/* a scope ends: all that points into it is dead until something new is put there */
/* the variable owns what it points to */
internal b32 is_owner(Walk *w, CXCursor decl) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (!o->path.size && !o->is_lent && clang_equalCursors(clang_getCanonicalCursor(o->decl), decl) &&
            own_now(w, o) == Own_Held)
            return b_true;
    }
    return b_false;
}

/* May the variable point to the very thing at s? It is of the same type, and wasn't taken from
 * another field: p = st->p, and then st->p is given up */
internal b32 may_be_at(Walk *w, View *view, Spot s) {
    String8 type = s.field ? Kind_HeadOf(s.field->sig.type) : Kind_NameBehind(w->l, clang_getCursorType(s.decl));
    if (!type.size || !Str8Match(view->type, type))
        return b_false;
    for (Loan *loan = w->loans; loan; loan = loan->next)
        if (clang_equalCursors(clang_getCanonicalCursor(loan->decl), view->decl))
            return !is_spot(loan->of) ||
                   (clang_equalCursors(loan->of.decl, s.decl) && path_within(loan->of.path, s.path));
    return b_true;
}

/* kept: also what was given to something there. Not so if only a field of a struct is
 * given up: what is in the others is as it was */
internal void end_scopes(Walk *w, Spot s, OriginSet *scopes, b32 kept, b32 is_cleared) {
    for (u32 i = 0; i < w->view_count; i++) {
        b32 is_itself = clang_equalCursors(w->views[i].decl, clang_getCanonicalCursor(s.decl));
        /* what is cleared is still an arena */
        is_itself |= is_cleared && w->views[i].is_arena;
        /* two that each own something have two things: next, when n is freed */
        is_itself |= is_owner(w, w->views[i].decl);
        b32 is_same = !is_cleared && may_be_at(w, &w->views[i], s);
        if (!is_itself && dies(&w->views[i], w->now.from[i], scopes, kept, w->sig != 0, is_same))
            w->now.view[i] = View_Dead;
    }
}

internal b32 holds_any(Walk *w, Spot s) {
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s) && (own_now(w, &w->owners[i]) & Own_Held))
            return b_true;
    return b_false;
}

internal void look_at_view(Walk *w, CXCursor c) {
    View *v = view_of(w, clang_getCursorReferenced(c));
    u8 is = v ? w->now.view[v - w->views] : View_Good;
    if (!(is & View_Dead))
        return;
    char const *how = is == View_Dead ? "points" : "may point";
    say_rule(w, clang_getCursorLocation(c), "region",
             Str8F(w->l->arena, "'%.*s' %s into a scope that was given up", Str8Expand(v->name), how));
}

internal b32 is_apart(Walk *w, Origin *scope, Origin *other) {
    if (other->kind == Origin_Static || scope->fresh || (scope->scratch && (other->no_scratch || other->fresh)))
        return b_true;
    return scope->apart && Region_Has(Region_Origins(w->l->arena, scope->apart), other);
}

/* Something may be made in an arena from before a scope that is still open. If
 * the two are one arena, it is made on top of the scope, and gone with it. */
internal void look_at_use(Walk *w, ArenaUse *use, Owner *o, Origin *scope) {
    for (OriginSet *a = Region_Origins(w->l->arena, use->region); a; a = a->next) {
        Origin *is = a->origin;
        b32 is_before = is->kind != Origin_Scope || is->order < scope->order;
        if (!is_before || is_apart(w, scope, is))
            continue;
        String8 name = o->name;
        String8 what =
            use->inside
                ? Str8F(w->l->arena,
                        "the function called may make things in an arena that is in this, and it may be the one "
                        "under '%.*s', which is open: they would be gone with it",
                        Str8Expand(name))
                : Str8F(w->l->arena,
                        "this arena may be the one under '%.*s', which is open: what is made here would be "
                        "gone with it. %.*s%.*s",
                        Str8Expand(name),
                        Str8Expand(scope->scratch ? Str8Lit("Give it to ScratchGet as a conflict")
                                                  : Str8Lit("If that is meant, push on the arena in '")),
                        Str8Expand(scope->scratch ? Str8Lit("") : Str8Cat2(w->l->arena, name, Str8Lit(".arena'"))));
        say_rule(w, clang_getCursorLocation(use->arg), "region", what);
    }
}

internal void look_at_arenas(Walk *w, CXCursor arg) {
    for (ArenaUse *use = w->facts->uses; use; use = use->next) {
        if (!clang_equalCursors(use->arg, arg))
            continue;
        for (u32 i = 0; i < w->owner_count; i++) {
            Owner *o = &w->owners[i];
            for (OriginSet *s = o->scopes; s && (own_now(w, o) & Own_Held); s = s->next)
                if (s->origin->kind == Origin_Scope)
                    look_at_use(w, use, o, s->origin);
        }
    }
}

/* one scope ends, and a later one is open that may lie on top of it */
internal void look_at_order(Walk *w, CXCursor c, CXCursor decl, OriginSet *ends, String8 name) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (clang_equalCursors(o->decl, decl) || !(own_now(w, o) & Own_Held))
            continue;
        for (OriginSet *later = o->scopes; later; later = later->next)
            for (OriginSet *s = ends; s; s = s->next)
                if (later->origin->kind == Origin_Scope && s->origin->kind == Origin_Scope &&
                    later->origin->order > s->origin->order && !is_apart(w, later->origin, s->origin))
                    say_rule(w, clang_getCursorLocation(c), "region",
                             Str8F(w->l->arena, "'%.*s' may lie on top of '%.*s', and must be given up first",
                                   Str8Expand(o->name), Str8Expand(name)));
    }
}

internal b32 holds_any(Walk *w, Spot s);
internal Spot loan_of(Walk *w, CXCursor decl);
internal void leave_lent(Walk *w, CXSourceLocation at, CXCursor only);

/* ---- giving and taking ---- */

internal CXCursor variable_in(CXCursor c) {
    c = strip(c);
    if (clang_getCursorKind(c) != CXCursor_DeclRefExpr)
        return clang_getNullCursor();
    CXCursor to = clang_getCursorReferenced(c);
    return is_local(to) ? to : clang_getNullCursor();
}

/* the function a call is to, by its signature */
internal SigNode *called(Walk *w, CXCursor call) {
    CXCursor fn = clang_getCursorReferenced(call);
    if (clang_getCursorKind(fn) != CXCursor_FunctionDecl)
        return 0;
    SigNode *sig = find_sig(w->l, cx_string(w->l->arena, clang_getCursorSpelling(fn)));
    return sig && !sig->sig.error.size ? sig : 0;
}

internal b32 makes_owned(Walk *w, CXCursor c) {
    c = strip_casts(c);
    SigNode *sig = clang_getCursorKind(c) == CXCursor_CallExpr ? called(w, c) : 0;
    return sig && sig->sig.type->inner->own;
}

/* what is at the place, or what it is in; and what is in it, but for a pointer that is
 * only asked whether it is 0 */
internal void use(Walk *w, CXCursor c, Spot s, b32 with_inside) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        b32 is_touched = clang_equalCursors(o->decl, s.decl) &&
                         (path_within(s.path, o->path) || (with_inside && path_within(o->path, s.path)));
        u8 is = is_touched ? own_now(w, o) : 0;
        if (!(is & Own_Gone))
            continue;
        char const *how =
            is == Own_Gone ? "'%.*s' is used after it was given up" : "'%.*s' may have been given up already";
        String8 name =
            is_uniform(w, (Spot){ .decl = s.decl }) ? cx_string(w->l->arena, clang_getCursorSpelling(s.decl)) : o->name;
        say(w, c, Str8F(w->l->arena, how, Str8Expand(name)));
        return;
    }
}

/* The function ends what its caller has: that is in its signature. `clears`: only
 * what is in it */
internal b32 mentions(SigType *t, String8 name) {
    for (; t; t = t->inner)
        if (t->kind == SigType_Arg && Str8Match(t->name, name))
            return b_true;
    return b_false;
}

internal void look_at_callers(Walk *w, CXCursor c, OriginSet *ends, String8 name) {
    SigType *params = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (OriginSet *o = ends; o; o = o->next) {
        if (o->origin->kind != Origin_Param || !o->origin->name.size || o->origin->name.str[0] != '\'')
            continue;
        b32 is_said = b_false;
        for (SigType *p = params; p; p = p->next)
            is_said |= (p->clears || p->own) && mentions(p, o->origin->name);
        if (!is_said)
            say_rule(
                w, clang_getCursorLocation(c), "region",
                Str8F(
                    w->l->arena,
                    "what the caller has in %.*s is gone after this ('%.*s'), and the signature doesn't say so: clears",
                    Str8Expand(o->origin->name), Str8Expand(name)));
    }
}

/* What is at the place goes to somebody else. moves: it only has another name now,
 * and what is there may still be looked at. False: nothing there can be given */
/* moves: it only has another name now. may_be_none: it goes where 0 is fine, too */
internal b32 give(Walk *w, CXCursor c, Spot s, String8 to, b32 moves, b32 is_raw, b32 none_is_fine) {
    Arena *arena = w->l->arena;
    owners_at(w, s);
    b32 has_self = b_false;
    for (u32 i = 0; i < w->owner_count; i++)
        has_self |= is_at(&w->owners[i], s) && w->owners[i].path.size == s.path.size;
    /* an arena, or what a library made, has its own way to end. A number has not */
    b32 is_known = b_false;
    for (u32 i = 0; i < w->owner_count; i++)
        is_known |= is_at(&w->owners[i], s) && w->owners[i].is_heap;
    CXType given = clang_getCursorType(strip_casts(c)); /* it is a void * to HeapRelease */
    CXType what = clang_getPointeeType(clang_getCanonicalType(given));
    b32 is_struct = what.kind == CXType_Record;
    is_known |= !is_struct || is_heap_type(w, Kind_NameBehind(w->l, given));
    if (is_raw && count_at(w, s) && (!has_self || !is_known)) {
        say(w, c, Str8F(arena, "'%.*s' isn't known to be on the heap itself: heap type, if it is", Str8Expand(s.name)));
        return b_false;
    }
    if (!count_at(w, s)) {
        say(w, c,
            Str8F(arena, "%.*s takes what is its own, and '%.*s' doesn't own it", Str8Expand(to), Str8Expand(s.name)));
        return b_false;
    }
    b32 as_one = is_raw || is_uniform(w, s);
    b32 is_told = b_false;
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (!is_at(o, s) || (is_raw && o->path.size != s.path.size))
            continue;
        u8 is = own_now(w, o);
        b32 may_be_none = none_is_fine || (o->is_option && o->path.size > s.path.size);
        String8 name = as_one ? s.name : o->name;
        char const *wrong = is == Own_Gone                     ? "'%.*s' is given up a second time"
                            : is & Own_Gone                    ? "'%.*s' may have been given up already"
                            : is == Own_Never && !may_be_none  ? "'%.*s' owns nothing here"
                            : (is & Own_Never) && !may_be_none ? "'%.*s' may own nothing yet"
                                                               : 0;
        if (wrong && !(as_one && is_told)) {
            say(w, c, Str8F(arena, wrong, Str8Expand(name)));
            is_told = b_true;
        }
        set_now(w, o, moves ? Own_Never : Own_Gone);
    }
    return b_true;
}

/* to a call, which ends it */
/* the owner that is the place itself, and no field in it */
internal Owner *self_at(Walk *w, Spot s) {
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s) && w->owners[i].path.size == s.path.size)
            return &w->owners[i];
    return 0;
}

/* HeapRelease(n): what a field of n still owns would be lost */
internal void look_at_left(Walk *w, CXCursor c, Spot s) {
    owners_at(w, s);
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        u8 is = is_at(o, s) && o->path.size > s.path.size ? own_now(w, o) : 0;
        if (is & Own_Held)
            say(w, c,
                Str8F(w->l->arena, "'%.*s' %s something, which is lost with '%.*s'", Str8Expand(o->name),
                      is == Own_Held ? "still owns" : "may still own", Str8Expand(s.name)));
        if (is)
            set_now(w, o, Own_Never);
    }
}

/* is_raw: it is freed as it is (HeapRelease), whatever type it has */
internal void give_to_call(Walk *w, CXCursor c, Spot s, String8 to, b32 is_raw, b32 none_is_fine) {
    if (is_raw)
        look_at_left(w, c, s);
    b32 is_its_own = s.path.size != 0;
    for (u32 i = 0; i < w->owner_count; i++)
        is_its_own |= is_at(&w->owners[i], s) && !w->owners[i].is_lent && (own_now(w, &w->owners[i]) & Own_Held);
    Spot loan = is_its_own ? s : loan_of(w, s.decl);
    if (is_spot(loan)) { /* p->arena = arena; and then arena is released */
        owners_at(w, loan);
        Owner *lender = self_at(w, loan);
        if (!is_its_own && lender && own_now(w, lender) == Own_Never) {
            say(w, c,
                Str8F(w->l->arena, "'%.*s' only looks at what '%.*s' owned, and that is somebody else's now",
                      Str8Expand(s.name), Str8Expand(loan.name)));
            return;
        }
        s = loan;
    }
    owners_at(w, s);
    /* a field, in a function without a signature: only what was put there is known */
    OriginSet *ends = s.path.size && !w->sig ? 0 : ends_of(w, s);
    if (count_at(w, s)) {
        look_at_order(w, c, s.decl, ends, s.name);
        look_at_callers(w, c, ends, s.name);
    }
    if (!give(w, c, s, to, b_false, is_raw, none_is_fine))
        return;
    end_scopes(w, s, ends, !s.path.size, b_false);
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s))
            end_scopes(w, s, w->owners[i].put, b_true, b_false);
}

/* what comes to be at a place, field by field */
typedef struct {
    b32 is_raw;      /* HeapNew: its fields own nothing yet */
    u8 whole;        /* Own_Held, Own_Never or both; 0: it is nothing that is owned */
    b32 by_field;    /* as below, and not all alike */
    OwnFields paths; /* after the place */
    u8 is[16];
} Taken;

internal Taken take_value(Walk *w, CXCursor value, b32 into_field, String8 to);

/* { .arena = ArenaAlloc(n) } */
internal Taken take_list(Walk *w, CXCursor list) {
    look_at_list(w, list);
    Taken t = { .by_field = b_true };
    CursorList parts = parts_of(w, list);
    String8 type = Kind_NameOf(w->l, clang_getCursorType(list));
    own_fields(w, type, (String8){ 0 }, &t.paths);
    for (u32 i = 0; i < t.paths.count; i++)
        t.is[i] = Own_Never;
    for (u32 i = 0; i < parts.count; i++) {
        CXCursor value = parts.v[i];
        Children in = children_of(value);
        b32 is_named = clang_getCursorKind(value) == CXCursor_UnexposedExpr && in.count == 2 &&
                       clang_getCursorKind(in.v[0]) == CXCursor_MemberRef;
        if (!is_named) {
            part(w, value);
            continue;
        }
        String8 name = cx_string(w->l->arena, clang_getCursorSpelling(clang_getCursorReferenced(in.v[0])));
        b32 is_own = Kind_IsOwn(Kind_FindField(w->l, type, name));
        Taken field = { 0 };
        if (is_own)
            field =
                take_value(w, in.v[1], b_true, Str8F(w->l->arena, "'%.*s.%.*s'", Str8Expand(type), Str8Expand(name)));
        if (!field.whole && !field.by_field)
            part(w, in.v[1]);
        for (u32 k = 0; k < t.paths.count; k++) {
            if (!path_within(t.paths.v[k], name))
                continue;
            String8 rest = Str8Skip(t.paths.v[k], Min(name.size + 1, t.paths.v[k].size));
            if (field.whole)
                t.is[k] = field.whole;
            for (u32 j = 0; field.by_field && j < field.paths.count; j++)
                if (Str8Match(field.paths.v[j], rest))
                    t.is[k] = field.is[j];
            t.whole |= t.is[k];
        }
    }
    if (!t.paths.count)
        t = (Taken){ 0 };
    return t;
}

/* The value, taken from where it is. A variable gives what it owns to another, or
 * to a field that is own; a field gives to a field, and only lends to a variable */
internal Taken take_value(Walk *w, CXCursor value, b32 into_field, String8 to) {
    value = strip(value);
    enum CXCursorKind k = clang_getCursorKind(value);
    if (makes_owned(w, value)) {
        value = strip_casts(value);
        SigType *result = called(w, value)->sig.type->inner;
        expression(w, value);
        return (Taken){ .is_raw = !Kind_HeadOf(result).size,
                        .whole = result->kind == SigType_Option ? Own_Held | Own_Never : Own_Held };
    }
    if (into_field && is_zero(value))
        return (Taken){ .whole = Own_Never };
    if (k == CXCursor_CompoundLiteralExpr) {
        Children in = children_of(value);
        value = in.count && in.count <= ArrayCount(in.v) ? in.v[in.count - 1] : value;
        k = clang_getCursorKind(value);
    }
    if (k == CXCursor_InitListExpr)
        return take_list(w, value);
    Children in = children_of(value);
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        part(w, in.v[0]);
        State before = w->now;
        refine(w, in.v[0], b_true);
        Taken yes = take_value(w, in.v[1], b_true, to);
        State after = w->now;
        w->now = before;
        refine(w, in.v[0], b_false);
        Taken no = take_value(w, in.v[2], b_true, to);
        merge(&w->now, &after);
        if (!((yes.whole | no.whole) & Own_Held) || yes.by_field || no.by_field) {
            w->now = before;
            return (Taken){ 0 };
        }
        b32 is_raw = (yes.is_raw || !(yes.whole & Own_Held)) && (no.is_raw || !(no.whole & Own_Held));
        return (Taken){ .is_raw = is_raw,
                        .whole = (u8)((yes.whole ? yes.whole : Own_Never) | (no.whole ? no.whole : Own_Never)) };
    }
    Spot from = spot_of(w, value);
    b32 is_whole = k == CXCursor_DeclRefExpr && count_at(w, from);
    b32 is_field = into_field && k == CXCursor_MemberRefExpr && Kind_IsOwn(from.field);
    if (!is_whole && !is_field)
        return (Taken){ 0 };
    if (is_field) { /* n->next, going somewhere else */
        look_at_deref(w, value, k);
        look_at_way(w, value);
    }
    owners_at(w, from);
    Taken t = { .by_field = b_true };
    for (u32 i = 0; i < w->owner_count && t.paths.count < ArrayCount(t.is); i++) {
        Owner *o = &w->owners[i];
        if (!is_at(o, from))
            continue;
        String8 rest = from.path.size ? Str8Skip(o->path, Min(from.path.size + 1, o->path.size)) : o->path;
        t.is[t.paths.count] = own_now(w, o) & (Own_Held | Own_Never);
        t.paths.v[t.paths.count++] = rest;
        t.whole |= own_now(w, o);
    }
    if (is_whole && !(t.whole & (Own_Held | Own_Gone)))
        return (Taken){ 0 }; /* it only looks at something: a variable that owns nothing */
    /* what is moved is told of at its new place, if there is nothing in it */
    give(w, value, from, to, into_field, b_false, b_true);
    t.whole = 0;
    if (t.paths.count == 1 && !t.paths.v[0].size)
        t = (Taken){ .whole = t.is[0] ? t.is[0] : Own_Held };
    return t;
}

internal b32 owns_fields(Walk *w, Spot s) {
    OwnFields fields = { 0 };
    own_fields(w, type_at_spot(w, s), s.path, &fields);
    return fields.count && owners_at(w, s);
}

internal b32 is_lent_at(Walk *w, Spot s) {
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s) && w->owners[i].is_lent)
            return b_true;
    return b_false;
}

/* the variable gets a value: is it one that a field owns? */
internal void note_loan(Walk *w, CXCursor decl, CXCursor value) {
    Loan *loan = PushStruct(w->l->arena, Loan);
    *loan = (Loan){ .next = w->loans, .decl = decl, .of = spot_of(w, value) };
    if (!loan->of.path.size || !Kind_IsOwn(loan->of.field) || clang_equalCursors(loan->of.decl, decl) ||
        clang_getCursorKind(strip(value)) != CXCursor_MemberRefExpr)
        loan->of = (Spot){ .decl = clang_getNullCursor() };
    w->loans = loan;
}

/* what it looks at; null if it is nothing that a field owns */
internal Spot loan_of(Walk *w, CXCursor decl) {
    for (Loan *loan = w->loans; loan; loan = loan->next)
        if (clang_equalCursors(loan->decl, decl))
            return loan->of;
    return (Spot){ .decl = clang_getNullCursor() };
}

/* w = r->packs.w; r->packs.w = 0; and it is w that owns it now. False: nobody has
 * looked at it */
internal b32 take_out(Walk *w, Spot field) {
    for (Loan *loan = w->loans; loan; loan = loan->next) {
        Spot now = loan_of(w, loan->decl);
        b32 is_it = is_spot(now) && clang_equalCursors(now.decl, field.decl) && Str8Match(now.path, field.path);
        if (!is_it)
            continue;
        u8 is = 0;
        for (u32 i = 0; i < w->owner_count; i++)
            if (is_at(&w->owners[i], field) && w->owners[i].path.size == field.path.size)
                is = own_now(w, &w->owners[i]);
        Spot taker = { .decl = loan->decl };
        owners_at(w, taker);
        u8 fields[OWN_MAX] = { 0 }; /* while it only looked, some may have been moved out: l->head = n->next */
        for (u32 i = 0; i < w->owner_count; i++)
            fields[i] = own_now(w, &w->owners[i]);
        if (!is || !owners_in(w, loan->decl))
            continue;
        for (u32 i = 0; i < w->owner_count; i++) {
            Owner *o = &w->owners[i];
            if (!is_at(o, taker))
                continue;
            u8 field_is = fields[i] | ((is & Own_Never) && (fields[i] & Own_Held) ? Own_Never : 0);
            set_now(w, o, o->path.size ? field_is : is);
        }
        loan->of = (Spot){ .decl = clang_getNullCursor() };
        return b_true;
    }
    return b_false;
}

/* is it there already, and would be lost? */
internal void look_at_written_over(Walk *w, CXCursor c, Spot s) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        u8 is = is_at(o, s) ? own_now(w, o) : 0;
        if (!(is & Own_Held))
            continue;
        say(w, c,
            Str8F(w->l->arena, "'%.*s' is written over while it %s something",
                  Str8Expand(is_uniform(w, s) ? s.name : o->name), is == Own_Held ? "owns" : "may own"));
        return;
    }
}

/* the scopes of what goes there: they end when that is given up */
internal void note_put(Walk *w, CXCursor value, Owner *o) {
    Spot from = spot_of(w, value);
    OriginSet *scopes = is_spot(from) && !from.path.size ? ends_of(w, from) : 0;
    for (OriginSet *s = scopes; s; s = s->next)
        if (s->origin->kind == Origin_Scope)
            Region_Add(w->l->arena, &o->put, s->origin);
}

internal void settle(Walk *w, CXCursor c, Spot to, Taken t) {
    if (!to.path.size || !holds_any(w, to) || !take_out(w, to))
        look_at_written_over(w, c, to);
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (!is_at(o, to))
            continue;
        String8 rest = to.path.size ? Str8Skip(o->path, Min(to.path.size + 1, o->path.size)) : o->path;
        u8 is = t.whole ? t.whole : Own_Never;
        for (u32 k = 0; t.by_field && k < t.paths.count; k++)
            if (Str8Match(t.paths.v[k], rest))
                is = t.is[k];
        if (!t.by_field && t.whole == Own_Held && o->is_option && rest.size)
            is = Own_Held | Own_Never;
        if (t.is_raw && rest.size)
            is = Own_Never;
        o->is_heap |= t.is_raw && !rest.size;
        set_now(w, o, is);
        if (o->path.size && (is & Own_Held))
            note_put(w, c, o);
    }
    /* the variable it was in looks at it now */
    Spot from = spot_of(w, c);
    if (to.path.size && is_spot(from) && !from.path.size && count_at(w, to) == 1) {
        Loan *loan = PushStruct(w->l->arena, Loan);
        *loan = (Loan){ .next = w->loans, .decl = from.decl, .of = to };
        w->loans = loan;
    }
}

/* c, which may be owned, goes into the variable, or a field in it that is own */
internal b32 put(Walk *w, CXCursor c, Spot to) {
    b32 into_field = to.path.size != 0;
    if (into_field && !owners_at(w, to))
        return b_false;
    /* T const *: what only looks can't free it, so it doesn't own it either */
    CXType type = clang_getCanonicalType(clang_getCursorType(to.decl));
    b32 looks = !into_field && type.kind == CXType_Pointer && clang_isConstQualifiedType(clang_getPointeeType(type));
    if (looks && !makes_owned(w, c))
        return b_false;
    Ty *of = into_field ? 0 : type_of_variable(w, to.decl);
    Num n = into_field && to.field ? num_from_sig(w, to.field->sig.type) : of ? num_from_type(w, of) : (Num){ 0 };
    Taken t = { .whole = Own_Never };
    if (!is_none_written(c, n) || !count_at(w, to))
        t = take_value(w, c, into_field,
                       into_field ? Str8F(w->l->arena, "'%.*s'", Str8Expand(to.name)) : Str8Lit("the variable"));
    b32 is_known = count_at(w, to) != 0;
    if (!t.whole && !t.by_field) {
        b32 is_lent = b_false;
        for (u32 i = 0; into_field && i < w->owner_count; i++)
            is_lent |= is_at(&w->owners[i], to) && w->owners[i].is_lent;
        if (is_lent)
            say(w, c,
                Str8F(w->l->arena, "'%.*s' owns what is in it, and this is somebody else's", Str8Expand(to.name)));
        if (is_known) { /* it only looks at something from now on */
            part(w, c);
            if (!into_field)
                leave_lent(w, clang_getCursorLocation(c), to.decl);
            if (into_field ? !holds_any(w, to) || !take_out(w, to) : !is_lent_at(w, to))
                look_at_written_over(w, c, to);
            for (u32 i = 0; i < w->owner_count; i++)
                if (is_at(&w->owners[i], to))
                    set_now(w, &w->owners[i], w->owners[i].is_lent && !into_field ? Own_AsBefore : Own_Never);
        }
        return is_known;
    }
    if (!into_field && !owners_in(w, to.decl))
        return b_true;
    settle(w, c, to, t);
    return b_true;
}

/* how two numbers compare, one by one */
typedef enum {
    Is_Equal,
    Is_Unequal,
    Is_Less,
    Is_Greater,
    Is_AtMost,
    Is_AtLeast,
    Is_Other
} Compared;

internal Num num_of(Walk *w, CXCursor c);
internal void set_none(Walk *w, CXCursor c, u8 is);
internal Compared compared_by(enum CXBinaryOperatorKind op);
internal void refine_numbers(Walk *w, CXCursor a, Compared how, CXCursor b, b32 is_true);

/* where p is known to be there, or not to be: if (p), if (!r->arena) */
internal void refine_pointer(Walk *w, CXCursor condition, b32 is_true) {
    b32 is_plain = clang_getCursorKind(condition) == CXCursor_DeclRefExpr ||
                   clang_getCursorKind(condition) == CXCursor_MemberRefExpr;
    if (is_plain && is_pointer(clang_getCursorType(condition)))
        set_pointer(w, spot_of(w, condition), is_true ? Ptr_There : Ptr_None);
    if (is_true)
        follow_links(w, variable_in(condition));
}

/* k < n, of numbers that can't be negative: n is more than 0. And n > 0, of any */
internal CXCursor greater_of(CXCursor c, b32 is_true) {
    Children in = children_of(c);
    enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(c);
    b32 is_second = is_true ? op == CXBinaryOperator_LT : op == CXBinaryOperator_GE;
    b32 is_first = is_true ? op == CXBinaryOperator_GT : op == CXBinaryOperator_LE;
    if (!is_first && !is_second)
        return clang_getNullCursor();
    CXCursor more = is_first ? in.v[0] : in.v[1], less = is_first ? in.v[1] : in.v[0];
    enum CXTypeKind k = clang_getCanonicalType(clang_getCursorType(less)).kind;
    b32 is_unsigned = k >= CXType_Bool && k <= CXType_UInt128;
    return is_unsigned || is_zero(less) ? more : clang_getNullCursor();
}

/* what is owned there is held, or there is none */
internal void refine_owner(Walk *w, CXCursor condition, b32 is_true) {
    Spot s = spot_of(w, condition);
    if (is_spot(s) && !s.path.size && !count_at(w, s))
        s = loan_of(w, s.decl);
    if (s.path.size)
        owners_at(w, s);
    for (u32 i = 0; is_spot(s) && i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        b32 is_it = is_at(o, s) && (o->path.size == s.path.size || !s.path.size);
        u8 is = is_it ? own_now(w, o) : 0;
        if (is == (Own_Held | Own_Never) && !(is_true && o->is_option && o->path.size > s.path.size))
            set_now(w, o, is_true ? Own_Held : Own_Never);
    }
}

internal void refine(Walk *w, CXCursor condition, b32 is_true) {
    condition = strip(condition);
    enum CXCursorKind k = clang_getCursorKind(condition);
    Children in = children_of(condition);
    if (k == CXCursor_UnaryOperator && in.count == 1 &&
        clang_getCursorUnaryOperatorKind(condition) == CXUnaryOperator_LNot) {
        refine(w, in.v[0], !is_true);
        return;
    }
    if (k == CXCursor_BinaryOperator && in.count == 2) {
        enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(condition);
        b32 both = (op == CXBinaryOperator_LAnd && is_true) || (op == CXBinaryOperator_LOr && !is_true);
        b32 is_equal = op == CXBinaryOperator_EQ;
        refine_numbers(w, in.v[0], compared_by(op), in.v[1], is_true);
        if (both) {
            refine(w, in.v[0], is_true);
            refine(w, in.v[1], is_true);
        } else if (op == CXBinaryOperator_LAnd || op == CXBinaryOperator_LOr) {
            /* the first settled it, or it didn't and the second did: if (d && d->arena) */
            State before = w->now;
            refine(w, in.v[0], is_true);
            State first = w->now;
            w->now = before;
            refine(w, in.v[0], !is_true);
            refine(w, in.v[1], is_true);
            merge(&w->now, &first);
        } else if ((is_equal || op == CXBinaryOperator_NE) && is_zero(in.v[1])) {
            refine(w, in.v[0], is_true != is_equal);
        } else if (op == CXBinaryOperator_Assign) { /* if ((p = f())) */
            refine(w, in.v[0], is_true);
        } else {
            CXCursor more = greater_of(condition, is_true);
            if (!clang_Cursor_isNull(more))
                refine(w, strip_casts(more), b_true);
        }
        return;
    }
    if (k == CXCursor_ConditionalOperator && in.count == 3) { /* c ? a : 0 isn't 0: so c was, and a isn't */
        b32 is_first = is_zero(in.v[2]);
        if (is_true && (is_first || is_zero(in.v[1]))) {
            refine(w, in.v[0], is_first);
            refine(w, strip_casts(is_first ? in.v[1] : in.v[2]), b_true);
        }
        return;
    }
    if (!is_pointer(clang_getCursorType(condition))) {
        Num n = num_of(w, condition);
        if (n.type && !n.none) /* none is 0 */
            set_none(w, condition, is_true ? Ptr_There : Ptr_None);
        if (is_true)
            follow_links(w, variable_in(condition));
        return;
    }
    refine_pointer(w, condition, is_true);
    refine_owner(w, condition, is_true);
}

internal b32 is_all_option(Walk *w, Spot s) {
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s) && !w->owners[i].is_option)
            return b_false;
    return b_true;
}

/* the way ends here for all that is declared deeper than `depth` */
internal void leave(Walk *w, CXSourceLocation at, u32 depth, char const *how) {
    Arena *arena = w->l->arena;
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (o->depth <= depth || o->is_lent)
            continue;
        u8 is = own_now(w, o);
        Spot whole = { .decl = o->decl, .name = cx_string(arena, clang_getCursorSpelling(o->decl)) };
        b32 as_one = is_uniform(w, whole);
        if (as_one && o->is_option && o->path.size && count_at(w, whole) > 1 && !is_all_option(w, whole))
            continue; /* told of with the rest */
        if (is & Own_Held) {
            Place from = place_of(w->l, clang_getCursorLocation(o->decl));
            say_at(w, at,
                   Str8F(arena, "%s '%.*s' (line %u) %s given up", how, Str8Expand(as_one ? whole.name : o->name),
                         from.line, is == Own_Held ? "is not" : "may not be"));
        }
        for (u32 k = 0; as_one && k < w->owner_count; k++)
            if (is_at(&w->owners[k], whole))
                set_now(w, &w->owners[k], Own_AsBefore);
        set_now(w, o, Own_AsBefore);
    }
}

/* the function ends: a struct that is somebody else's has all it had */
internal void leave_lent(Walk *w, CXSourceLocation at, CXCursor only) {
    CXCursor told = clang_getNullCursor();
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        b32 is_looked_at = clang_Cursor_isNull(only) || clang_equalCursors(only, o->decl);
        u8 is = o->is_lent && is_looked_at ? own_now(w, o) : 0;
        b32 is_missing = (is & Own_Never) && !o->is_option;
        if ((!(is & Own_Gone) && !is_missing) || clang_equalCursors(told, o->decl))
            continue;
        Spot whole = { .decl = o->decl, .name = cx_string(w->l->arena, clang_getCursorSpelling(o->decl)) };
        b32 as_one = is_uniform(w, whole) && count_at(w, whole) > 1;
        if (as_one)
            told = o->decl;
        say_at(w, at,
               Str8F(w->l->arena, "%s, and '%.*s' %s: nothing was put back%s",
                     clang_Cursor_isNull(only) ? "returns" : "goes on to another",
                     Str8Expand(as_one ? whole.name : o->name),
                     is & Own_Held ? "may have been given up" : "was given up",
                     o->is_option ? " (0, if there is to be nothing)" : ""));
    }
}

/* ---- what may be 0 ----
 * `T ptr option` may be 0, and any other pointer is taken not to be: a function's
 * result, its parameter, a field. An option is tested before it is used. */

internal SigType *without_option(SigType *t) {
    while (t && t->kind == SigType_Option)
        t = t->inner;
    return t;
}

internal b32 is_ptr_sig(SigType *t) {
    return t && t->kind != SigType_Option && Kind_IsPtr(t);
}

/* what the function's own signature says of its parameter */
internal b32 is_option_param(Walk *w, CXCursor decl) {
    SigType *param = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (int i = 0; param && i < clang_Cursor_getNumArguments(w->function); i++, param = param->next)
        if (clang_equalCursors(clang_Cursor_getArgument(w->function, (unsigned)i), decl))
            return param->kind == SigType_Option;
    return b_false;
}

/* 0: it isn't followed */
internal Pointer *pointer_at(Walk *w, Spot s) {
    if (!is_spot(s))
        return 0;
    for (u32 i = 0; i < w->pointer_count; i++)
        if (clang_equalCursors(w->pointers[i].decl, s.decl) && Str8Match(w->pointers[i].path, s.path))
            return &w->pointers[i];
    if (w->pointer_count == PTR_MAX)
        return 0;
    b32 is_option = s.path.size ? s.field && s.field->sig.type->kind == SigType_Option : is_option_param(w, s.decl);
    Pointer *p = &w->pointers[w->pointer_count++];
    *p = (Pointer){ .decl = s.decl, .path = s.path, .before = Ptr_There | (is_option ? Ptr_None : 0) };
    return p;
}

internal void set_pointer(Walk *w, Spot s, u8 is) {
    Pointer *p = pointer_at(w, s);
    if (!p)
        return;
    w->now.ptr[p - w->pointers] = is;
    /* it is there, whatever else is 0 */
    for (u32 i = 0; i < w->link_count && is == Ptr_There; i++)
        if (w->links[i].to == (u32)(p - w->pointers))
            w->now.link[i] = 1;
}

/* ---- if this isn't 0, that isn't ---- */

internal u8 pointer_is(Walk *w, State const *state, u32 at) {
    u8 is = state->ptr[at];
    return is & Ptr_AsBefore ? (u8)((is & ~Ptr_AsBefore) | w->pointers[at].before) : is;
}

/* a local variable, and nobody has its address */
internal b32 is_linkable(Walk *w, CXCursor decl) {
    if (clang_Cursor_isNull(decl) || !is_local(decl))
        return b_false;
    for (Exposed *e = w->exposed; e; e = e->next)
        if (clang_equalCursors(e->decl, decl))
            return b_false;
    return b_true;
}

/* decl is written to: what was linked to it is no more. A pointer that is there stays there.
 * is_only_moved: p += 4, which is 0 no more often than p was */
internal void cut_links(Walk *w, CXCursor decl, b32 is_only_moved) {
    for (u32 i = 0; i < w->link_count; i++) {
        Link *l = &w->links[i];
        b32 is_to = !is_only_moved && clang_equalCursors(w->pointers[l->to].decl, decl);
        if (is_to) /* set_pointer brings it back, if what is written is there */
            w->now.link[i] = 0;
        else if (clang_equalCursors(l->from, decl))
            w->now.link[i] = pointer_is(w, &w->now, l->to) == Ptr_There;
    }
}

/* &n: from here on n may change at any time */
internal void expose(Walk *w, CXCursor decl) {
    if (!is_linkable(w, decl))
        return;
    Exposed *e = PushStruct(w->l->arena, Exposed);
    *e = (Exposed){ .next = w->exposed, .decl = decl };
    w->exposed = e;
    for (u32 i = 0; i < w->link_count; i++)
        if (clang_equalCursors(w->links[i].from, decl) || clang_equalCursors(w->pointers[w->links[i].to].decl, decl))
            w->now.link[i] = 0;
}

internal void link_to(Walk *w, CXCursor from, CXCursor to) {
    Pointer *p = pointer_at(w, (Spot){ .decl = to });
    if (!p)
        return;
    u32 at = 0, is = (u32)(p - w->pointers);
    while (at < w->link_count && !(clang_equalCursors(w->links[at].from, from) && w->links[at].to == is))
        at++;
    if (at == LINK_MAX)
        return;
    if (at == w->link_count)
        w->links[w->link_count++] = (Link){ .from = from, .to = is };
    w->now.link[at] = 1;
}

/* decl isn't 0. So what else isn't? */
internal void follow_links(Walk *w, CXCursor decl) {
    if (!is_linkable(w, decl))
        return;
    for (u32 i = 0; i < w->link_count; i++) {
        Link l = w->links[i];
        if (!w->now.link[i] || !clang_equalCursors(l.from, decl) || pointer_is(w, &w->now, l.to) == Ptr_There)
            continue;
        CXCursor next = w->pointers[l.to].decl;
        set_pointer(w, (Spot){ .decl = next }, Ptr_There);
        follow_links(w, next);
    }
}

/* The variable that says of `to`, a pointer, that it is there, after `to = value`: k, for
 * `k ? place_for(k) : 0` and for `k` */
internal CXCursor told_by(Walk *w, CXCursor value) {
    value = strip_casts(value);
    Children in = children_of(value);
    if (clang_getCursorKind(value) != CXCursor_ConditionalOperator || in.count != 3)
        return variable_in(value);
    CXCursor by = variable_in(strip_casts(in.v[0]));
    if (clang_Cursor_isNull(by) || !is_zero(in.v[2]))
        return clang_getNullCursor();
    State before = w->now;
    refine(w, in.v[0], b_true);
    b32 is_there = null_of(w, in.v[1]) == Ptr_There;
    w->now = before;
    return is_there ? by : clang_getNullCursor();
}

/* to = value: is what isn't 0 if `to` isn't, and what says that `to` isn't */
internal void note_links(Walk *w, CXCursor to, CXCursor value) {
    if (!is_linkable(w, to)) {
        cut_links(w, to, b_false);
        return;
    }
    CXCursor there[16];
    u32 count = 0;
    State before = w->now;
    refine(w, strip_casts(value), b_true);
    for (u32 i = 0; i < w->pointer_count && count < ArrayCount(there); i++) {
        Pointer *p = &w->pointers[i];
        b32 is_news = (pointer_is(w, &before, i) & Ptr_None) && pointer_is(w, &w->now, i) == Ptr_There;
        if (is_news && !p->path.size && is_linkable(w, p->decl) && !clang_equalCursors(p->decl, to))
            there[count++] = p->decl;
    }
    w->now = before;
    CXCursor by = is_pointer(clang_getCursorType(to)) ? told_by(w, value) : clang_getNullCursor();
    cut_links(w, to, b_false);
    for (u32 i = 0; i < count; i++)
        link_to(w, to, there[i]);
    if (is_linkable(w, by) && !clang_equalCursors(by, to))
        link_to(w, by, to);
}

/* What is in the place was written to: of the pointers in it, only what their
 * signatures say is known. The place itself is told apart */
internal void forget_pointers(Walk *w, Spot s) {
    for (u32 i = 0; is_spot(s) && i < w->pointer_count; i++) {
        Pointer *p = &w->pointers[i];
        if (clang_equalCursors(p->decl, s.decl) && p->path.size > s.path.size && path_within(p->path, s.path))
            w->now.ptr[i] = Ptr_AsBefore;
    }
}

/* the p of p + n, n + p and p - n */
internal CXCursor offset_from(CXCursor c) {
    Children in = children_of(c);
    if (clang_getCursorKind(c) != CXCursor_BinaryOperator || in.count != 2 || !is_pointer(clang_getCursorType(c)))
        return clang_getNullCursor();
    enum CXBinaryOperatorKind op = clang_getCursorBinaryOperatorKind(c);
    if (op != CXBinaryOperator_Add && op != CXBinaryOperator_Sub)
        return clang_getNullCursor();
    return strip_casts(is_pointer(clang_getCursorType(in.v[0])) ? in.v[0] : in.v[1]);
}

internal u8 null_of(Walk *w, CXCursor c) {
    if (is_zero(c))
        return Ptr_None;
    c = strip_casts(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_CallExpr) {
        SigNode *sig = called(w, c);
        return sig && sig->sig.type->inner->kind == SigType_Option ? Ptr_There | Ptr_None : Ptr_There;
    }
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        State before = w->now;
        refine(w, in.v[0], b_true);
        u8 yes = null_of(w, in.v[1]);
        w->now = before;
        refine(w, in.v[0], b_false);
        u8 no = null_of(w, in.v[2]);
        w->now = before;
        return yes | no;
    }
    if (k == CXCursor_BinaryOperator && in.count == 2 &&
        clang_getCursorBinaryOperatorKind(c) == CXBinaryOperator_Assign)
        return null_of(w, in.v[1]);
    CXCursor based = offset_from(c);
    if (!clang_Cursor_isNull(based))
        return null_of(w, based); /* p + 24 is no better than p */
    if (k != CXCursor_DeclRefExpr && k != CXCursor_MemberRefExpr)
        return Ptr_There;
    Pointer *p = is_pointer(clang_getCursorType(c)) ? pointer_at(w, spot_of(w, c)) : 0;
    if (!p) { /* v.v[i]->next: not followed, and its signature still holds */
        SigNode *field = 0;
        if (k == CXCursor_MemberRefExpr) {
            CXCursor f = clang_getCursorReferenced(c);
            field = Kind_FindField(w->l, Kind_NameOf(w->l, clang_getCursorType(clang_getCursorSemanticParent(f))),
                                   cx_string(w->l->arena, clang_getCursorSpelling(f)));
        }
        return field && field->sig.type->kind == SigType_Option ? Ptr_There | Ptr_None : Ptr_There;
    }
    u8 is = w->now.ptr[p - w->pointers];
    return is & Ptr_AsBefore ? (u8)((is & ~Ptr_AsBefore) | p->before) : is;
}

/* told once: from there on it is taken to be there. from: c without what is around it */
internal void say_absent(Walk *w, CXCursor c, CXCursor from, u8 is, String8 none, String8 wants) {
    Spot s = spot_of(w, from);
    String8 name =
        is_spot(s) && s.name.size ? Str8F(w->l->arena, "'%.*s'", Str8Expand(s.name))
        : clang_getCursorKind(from) == CXCursor_CallExpr
            ? Str8F(w->l->arena, "what '%.*s' gives", Str8Expand(cx_string(w->l->arena, clang_getCursorSpelling(from))))
            : Str8Lit("this");
    say_rule(w, clang_getCursorLocation(c), "option",
             Str8F(w->l->arena, "%.*s %s %.*s%.*s", Str8Expand(name), is == Ptr_None ? "is" : "may be",
                   Str8Expand(none), Str8Expand(wants)));
    if (is_spot(s) && is != Ptr_None)
        set_pointer(w, s, Ptr_There);
}

internal void look_at_null(Walk *w, CXCursor c, String8 wants) {
    if (!is_pointer(clang_getCursorType(c)))
        return;
    u8 is = null_of(w, c);
    if (!(is & Ptr_None))
        return;
    CXCursor from = strip_casts(c);
    for (CXCursor in = offset_from(from); !clang_Cursor_isNull(in); in = offset_from(in))
        from = in;
    say_absent(w, c, from, is, Str8Lit("0"), wants);
}

/* ---- numbers that may be none: newtype Ix = u32 none -1 ---- */

internal Num num_named(Walk *w, String8 name) {
    SigNode *type = Kind_FindType(w->l, name);
    if (!type || !type->sig.none.size)
        return (Num){ 0 };
    NamedType *in_c = Kind_CNumber(w->l, type);
    CXType c = in_c ? clang_getCanonicalType(in_c->type) : (CXType){ 0 };
    long long size = in_c ? clang_Type_getSizeOf(c) : 4; /* int has no typedef */
    b32 is_signed = in_c ? c.kind >= CXType_Char_S && c.kind <= CXType_Int128 : b_true;
    u64 mask = size >= 8 || size < 1 ? ~(u64)0 : ((u64)1 << (size * 8)) - 1;
    return (Num){ .type = type, .none = type->sig.none_is & mask, .mask = mask, .is_signed = is_signed };
}

internal Num num_from_sig(Walk *w, SigType *t) {
    b32 is_option = t && t->kind == SigType_Option;
    while (t && (t->kind == SigType_Option || t->kind == SigType_Const || t->kind == SigType_Arg))
        t = t->inner;
    Num n = t && t->kind == SigType_Name ? num_named(w, t->name) : (Num){ 0 };
    n.is_option = is_option;
    n.is_said = b_true;
    return n;
}

internal Num num_from_type(Walk *w, Ty *t) {
    t = Solve_Known(t);
    if (t->kind != Ty_Number)
        return (Num){ 0 };
    Number *is = Solve_Number(t);
    Num n = is->state == Number_New ? num_named(w, is->is->name) : (Num){ 0 };
    n.is_option = is->maybe;
    n.is_said = !is->open;
    return n;
}

/* what is in T ptr 'r option */
internal SigType *behind_pointer(SigType *t) {
    while (t && t->kind != SigType_Ptr)
        t = t->kind == SigType_Option || t->kind == SigType_Const || t->kind == SigType_Arg ? t->inner : 0;
    return t ? t->inner : 0;
}

internal Ty *type_of_variable(Walk *w, CXCursor decl) {
    decl = clang_getCanonicalCursor(decl);
    for (Variable *v = w->facts->variables; v; v = v->next)
        if (clang_equalCursors(v->decl, decl))
            return v->type;
    return 0;
}

internal SigNode *field_said(Walk *w, CXCursor member) {
    CXCursor f = clang_getCursorReferenced(member);
    return Kind_FindField(w->l, Kind_NameOf(w->l, clang_getCursorType(clang_getCursorSemanticParent(f))),
                          cx_string(w->l->arena, clang_getCursorSpelling(f)));
}

/* what an item is of the array that call pushes on: NodesPush, NodesPushInPlace */
internal Num num_pushed(Walk *w, CXCursor call, String8 suffix) {
    CXCursor fn = clang_getCursorReferenced(call);
    if (!w->has_none || clang_getCursorKind(fn) != CXCursor_FunctionDecl || !made_by_library(w->l, fn))
        return (Num){ 0 };
    String8 name = cx_string(w->l->arena, clang_getCursorSpelling(fn));
    if (name.size <= suffix.size || !Str8Match(Str8Suffix(name, suffix.size), suffix))
        return (Num){ 0 };
    SigNode *v = Kind_FindField(w->l, Str8Chop(name, suffix.size), Str8Lit("v"));
    return v ? num_from_sig(w, behind_pointer(v->sig.type)) : (Num){ 0 };
}

/* NodesPush(arena, &nodes, n) */
internal void look_at_push(Walk *w, CXCursor c) {
    Num n = num_pushed(w, c, Str8Lit("Push"));
    int count = clang_Cursor_getNumArguments(c);
    if (n.type && !n.is_option && count > 0)
        look_at_none(w, clang_Cursor_getArgument(c, (unsigned)count - 1), n,
                     Str8Lit(", and the items of the array are no option"));
}

/* what kind of number is c? */
internal Num num_of(Walk *w, CXCursor c) {
    Num no = { 0 };
    if (!w->has_none)
        return no;
    c = strip_casts(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_CallExpr) {
        SigNode *sig = called(w, c);
        return sig ? num_from_sig(w, sig->sig.type->inner) : no;
    }
    if (k == CXCursor_MemberRefExpr) {
        SigNode *field = field_said(w, c);
        return field ? num_from_sig(w, field->sig.type) : no;
    }
    if (k == CXCursor_DeclRefExpr) {
        Ty *t = type_of_variable(w, clang_getCursorReferenced(c));
        return t ? num_from_type(w, t) : no;
    }
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        Num yes = num_of(w, in.v[1]);
        return yes.type ? yes : num_of(w, in.v[2]);
    }
    if (k == CXCursor_BinaryOperator && in.count == 2 &&
        clang_getCursorBinaryOperatorKind(c) == CXBinaryOperator_Assign)
        return num_of(w, in.v[0]);
    b32 is_star = k == CXCursor_UnaryOperator && clang_getCursorUnaryOperatorKind(c) == CXUnaryOperator_Deref;
    if (!is_star && !(k == CXCursor_ArraySubscriptExpr && in.count == 2))
        return no;
    CXCursor base = strip_casts(in.v[0]);
    enum CXCursorKind of = clang_getCursorKind(base);
    if (of == CXCursor_MemberRefExpr) {
        SigNode *field = field_said(w, base);
        return field ? num_from_sig(w, behind_pointer(field->sig.type)) : no;
    }
    if (of == CXCursor_CallExpr) {
        SigNode *sig = called(w, base);
        return sig ? num_from_sig(w, behind_pointer(sig->sig.type->inner))
                   : num_pushed(w, base, Str8Lit("PushInPlace"));
    }
    Ty *t = of == CXCursor_DeclRefExpr ? type_of_variable(w, clang_getCursorReferenced(base)) : 0;
    t = t ? Solve_Known(t) : 0;
    return t && t->kind == Ty_Ptr ? num_from_type(w, t->inner) : no;
}

/* a number that is written there: 7, -1, (u32)~0, an enum's */
internal b32 is_written_number(CXCursor c) {
    c = strip_casts(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_IntegerLiteral)
        return b_true;
    if (k == CXCursor_DeclRefExpr)
        return clang_getCursorKind(clang_getCursorReferenced(c)) == CXCursor_EnumConstantDecl;
    if (k == CXCursor_UnaryOperator && in.count == 1)
        return clang_getCursorUnaryOperatorKind(c) != CXUnaryOperator_AddrOf && is_written_number(in.v[0]);
    return k == CXCursor_BinaryOperator && in.count == 2 && is_written_number(in.v[0]) && is_written_number(in.v[1]);
}

internal b32 number_written(CXCursor c, u64 *is) {
    if (!is_written_number(c))
        return b_false;
    CXEvalResult r = clang_Cursor_Evaluate(strip(c));
    b32 is_int = r && clang_EvalResult_getKind(r) == CXEval_Int;
    if (is_int)
        *is = clang_EvalResult_isUnsignedInt(r) ? clang_EvalResult_getAsUnsigned(r)
                                                : (u64)clang_EvalResult_getAsLongLong(r);
    if (r)
        clang_EvalResult_dispose(r);
    return is_int;
}

/* may c, as one of n's, be none? Ptr_There, Ptr_None or both */
internal u8 none_of(Walk *w, CXCursor c, Num n) {
    u64 is = 0;
    if (number_written(c, &is))
        return (is & n.mask) == n.none ? Ptr_None : Ptr_There;
    c = strip_casts(c);
    enum CXCursorKind k = clang_getCursorKind(c);
    Children in = children_of(c);
    if (k == CXCursor_ConditionalOperator && in.count == 3) {
        State before = w->now;
        refine(w, in.v[0], b_true);
        u8 yes = none_of(w, in.v[1], n);
        w->now = before;
        refine(w, in.v[0], b_false);
        u8 no = none_of(w, in.v[2], n);
        w->now = before;
        return yes | no;
    }
    if (k == CXCursor_BinaryOperator && in.count == 2 &&
        clang_getCursorBinaryOperatorKind(c) == CXBinaryOperator_Assign)
        return none_of(w, in.v[1], n);
    Num own = num_of(w, c);
    if (!own.type)
        return Ptr_There;
    b32 is_place = k == CXCursor_DeclRefExpr || k == CXCursor_MemberRefExpr;
    Pointer *p = is_place ? pointer_at(w, spot_of(w, c)) : 0;
    if (p)
        return pointer_is(w, &w->now, (u32)(p - w->pointers));
    return own.is_option ? Ptr_There | Ptr_None : Ptr_There;
}

/* -1, where n's none is that */
internal b32 is_none_written(CXCursor c, Num n) {
    u64 is = 0;
    return n.type && number_written(c, &is) && (is & n.mask) == n.none;
}

/* of: what it is to be, if c itself doesn't say */
internal void look_at_none(Walk *w, CXCursor c, Num of, String8 wants) {
    Num n = of.type ? of : num_of(w, c);
    u8 is = n.type ? none_of(w, c, n) : Ptr_There;
    if (is & Ptr_None)
        say_absent(w, c, strip_casts(c), is, n.type->sig.none, wants);
}

/* `to` gets c: a field or an item that isn't an option must not be none */
internal void look_at_none_put(Walk *w, CXCursor to, CXCursor c) {
    CXCursor place = strip_casts(to);
    Num n = num_of(w, place);
    if (!n.type || clang_getCursorKind(place) == CXCursor_DeclRefExpr)
        return;
    if (n.is_said && !n.is_option)
        look_at_none(w, c, n, Str8Lit(", and what it is put in is no option"));
}

/* { .src = a, .dst = NONE } */
internal enum CXVisitorResult take_field_of(CXCursor field, CXClientData data) {
    CursorList *out = data;
    if (out->count < out->cap)
        out->v[out->count++] = field;
    return CXVisit_Continue;
}

internal void look_at_list(Walk *w, CXCursor list) {
    CXType type = clang_getCanonicalType(clang_getCursorType(list));
    if (!w->has_none || type.kind != CXType_Record)
        return;
    CursorList fields = { .v = PushArray(w->l->arena, CXCursor, 64), .cap = 64 };
    clang_Type_visitFields(type, take_field_of, &fields);
    CursorList parts = parts_of(w, list);
    for (u32 i = 0; i < parts.count; i++) {
        CXCursor value = parts.v[i];
        Children in = children_of(value);
        b32 is_named = clang_getCursorKind(value) == CXCursor_UnexposedExpr && in.count == 2 &&
                       clang_getCursorKind(in.v[0]) == CXCursor_MemberRef;
        if (!is_named && i >= fields.count)
            continue;
        CXCursor field = is_named ? clang_getCursorReferenced(in.v[0]) : fields.v[i];
        String8 name = cx_string(w->l->arena, clang_getCursorSpelling(field));
        SigNode *said = Kind_FindField(w->l, Kind_NameOf(w->l, clang_getCursorType(list)), name);
        Num n = said ? num_from_sig(w, said->sig.type) : (Num){ 0 };
        if (n.type && !n.is_option)
            look_at_none(w, is_named ? in.v[1] : value, n,
                         Str8F(w->l->arena, ", and '%.*s' is no option", Str8Expand(name)));
    }
}

/* the place has it, or it is none: also of a descriptor that is own */
internal void set_none(Walk *w, CXCursor c, u8 is) {
    c = strip_casts(c);
    Children in = children_of(c);
    b32 is_put = clang_getCursorKind(c) == CXCursor_BinaryOperator && in.count == 2 &&
                 clang_getCursorBinaryOperatorKind(c) == CXBinaryOperator_Assign;
    if (is_put)
        c = strip_casts(in.v[0]);
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k != CXCursor_DeclRefExpr && k != CXCursor_MemberRefExpr)
        return;
    set_pointer(w, spot_of(w, c), is);
    refine_owner(w, c, is == Ptr_There);
}

internal Compared compared_by(enum CXBinaryOperatorKind op) {
    switch (op) {
    case CXBinaryOperator_EQ:
        return Is_Equal;
    case CXBinaryOperator_NE:
        return Is_Unequal;
    case CXBinaryOperator_LT:
        return Is_Less;
    case CXBinaryOperator_GT:
        return Is_Greater;
    case CXBinaryOperator_LE:
        return Is_AtMost;
    case CXBinaryOperator_GE:
        return Is_AtLeast;
    default:
        return Is_Other;
    }
}

internal b32 holds_of(Compared how, b32 is_less, b32 is_equal) {
    switch (how) {
    case Is_Equal:
        return is_equal;
    case Is_Unequal:
        return !is_equal;
    case Is_Less:
        return is_less;
    case Is_Greater:
        return !is_less && !is_equal;
    case Is_AtMost:
        return is_less || is_equal;
    default:
        return !is_less;
    }
}

/* c `how` other, and that is so. What does it say of c? */
internal void learn_none(Walk *w, CXCursor c, Compared how, CXCursor other) {
    Num n = num_of(w, c);
    if (!n.type)
        return;
    u64 v = 0;
    if (number_written(other, &v)) {
        u64 top = (n.mask >> 1) + 1; /* the sign's bit: with it turned, signed numbers are in order */
        u64 turn = n.is_signed ? top : 0;
        v &= n.mask;
        b32 none_fits = holds_of(how, (n.none ^ turn) < (v ^ turn), n.none == v);
        b32 only_none =
            (how == Is_Equal && n.none == v) || (n.is_signed && n.none == n.mask && none_fits && /* fd < 0 */
                                                 ((how == Is_Less && !v) || (how == Is_AtMost && v == n.none)));
        if (!none_fits || only_none)
            set_none(w, c, none_fits ? Ptr_None : Ptr_There);
        return;
    }
    /* less than some number: not the last there is */
    b32 is_last = !n.is_signed && n.none == n.mask && how == Is_Less;
    b32 is_first = !n.is_signed && !n.none && how == Is_Greater;
    u8 is = how == Is_Equal || how == Is_Unequal ? none_of(w, other, n) : Ptr_There | Ptr_None;
    if (is_last || is_first || (how == Is_Equal && is == Ptr_There) || (how == Is_Unequal && is == Ptr_None))
        set_none(w, c, Ptr_There);
}

internal void refine_numbers(Walk *w, CXCursor a, Compared how, CXCursor b, b32 is_true) {
    Compared const otherwise[] = { Is_Unequal, Is_Equal, Is_AtLeast, Is_AtMost, Is_Greater, Is_Less };
    Compared const turned[] = { Is_Equal, Is_Unequal, Is_Greater, Is_Less, Is_AtLeast, Is_AtMost };
    if (!w->has_none || how == Is_Other)
        return;
    if (!is_true)
        how = otherwise[how];
    learn_none(w, a, how, b);
    learn_none(w, b, turned[how], a);
}

/* p->x, *p, p[i] */
internal void look_at_deref(Walk *w, CXCursor c, enum CXCursorKind k) {
    Children in = children_of(c);
    b32 is_star = k == CXCursor_UnaryOperator && clang_getCursorUnaryOperatorKind(c) == CXUnaryOperator_Deref;
    b32 is_index = k == CXCursor_ArraySubscriptExpr && in.count == 2;
    /* s.v[i]: v is 0 only where count is, and the bounds check ends that */
    if (is_index && Lint_IsCounted(clang_getCursorType(strip(in.v[0]))))
        return;
    if (in.count && (k == CXCursor_MemberRefExpr || is_star || is_index))
        look_at_null(w, in.v[0], Str8Lit(", and is used"));
}

internal void look_at_null_args(Walk *w, CXCursor c, SigNode *sig) {
    Arena *arena = w->l->arena;
    SigType *param = sig ? sig->sig.type->params : 0;
    int count = clang_Cursor_getNumArguments(c);
    for (int i = 0; i < count && param; i++, param = param->next) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        String8 wants = Str8F(arena, ", and argument %d of '%.*s' must not be", i + 1, Str8Expand(sig->sig.name));
        Num n = num_from_sig(w, param);
        if (is_ptr_sig(param))
            look_at_null(w, arg, wants);
        else if (n.type && !n.is_option)
            look_at_none(w, arg, n, wants);
    }
}

/* what a call was given a pointer to, it may have written to */
internal void forget_args(Walk *w, CXCursor c, SigNode *sig) {
    SigType *param = sig ? sig->sig.type->params : 0;
    int count = clang_Cursor_getNumArguments(c);
    for (int i = 0; i < count; i++, param = param ? param->next : 0) {
        CXCursor arg = strip_casts(clang_Cursor_getArgument(c, (unsigned)i));
        CXType type = clang_getCanonicalType(clang_getCursorType(arg));
        if (type.kind != CXType_Pointer || clang_isConstQualifiedType(clang_getPointeeType(type)))
            continue;
        Spot s = spot_of(w, arg);
        forget_pointers(w, s);
        b32 is_address = clang_getCursorKind(arg) == CXCursor_UnaryOperator &&
                         (is_pointer(clang_getPointeeType(type)) || num_of(w, children_of(arg).v[0]).type);
        if (!is_address)
            continue;
        SigType *out = without_option(param); /* T ptr option ptr: what is put there may be 0 */
        while (out && out->kind == SigType_Arg)
            out = out->inner;
        b32 is_option = out && out->kind == SigType_Ptr && out->inner->kind == SigType_Option;
        set_pointer(w, s, is_option ? Ptr_There | Ptr_None : Ptr_There);
    }
}

/* the place gets a value */
internal void note_written(Walk *w, CXCursor to, u8 is) {
    Spot s = spot_of(w, to);
    if (!is_spot(s))
        return;
    forget_pointers(w, s);
    b32 is_behind = clang_getCursorKind(strip(to)) == CXCursor_UnaryOperator; /* *out = p: out is as it was */
    if (is && !is_behind)
        set_pointer(w, s, is);
}

/* ---- locks ---- */

/* the parameter that path begins with has this word in the signature */
internal b32 is_of_param(Walk *w, String8 path, SigLock lock) {
    SigType *param = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (int i = 0; param && i < clang_Cursor_getNumArguments(w->function); i++, param = param->next) {
        String8 name =
            cx_string(w->l->arena, clang_getCursorSpelling(clang_Cursor_getArgument(w->function, (unsigned)i)));
        if (param->lock == lock && Path_IsIn(path, name))
            return b_true;
    }
    return b_false;
}

/* who calls holds it, by the signature */
internal b32 is_held_by_caller(Walk *w, String8 path) {
    return is_of_param(w, path, SigLock_Locked) || is_of_param(w, path, SigLock_Unlocks);
}

internal u8 *lock_state(Walk *w, CXCursor at, String8 path) {
    for (u32 i = 0; i < w->lock_count; i++)
        if (Str8Match(w->locks[i].path, path))
            return &w->now.lock[i];
    if (w->lock_count == LOCK_MAX)
        return 0;
    w->locks[w->lock_count] = (Lock){ .path = path,
                                      .line = place_of(w->l, clang_getCursorLocation(at)).line,
                                      .is_callers = is_held_by_caller(w, path) };
    return &w->now.lock[w->lock_count++];
}

/* Own_Held, Own_Never or both */
internal u8 lock_now(Walk *w, u32 i) {
    u8 is = w->now.lock[i];
    if (!(is & Own_AsBefore))
        return is;
    u8 before = w->locks[i].is_callers ? Own_Held : Own_Never;
    return (u8)((is & ~Own_AsBefore) | before);
}

/* some lock that is `path`, or in it, is held */
internal u8 held_in(Walk *w, String8 path) {
    u8 is = 0;
    for (u32 i = 0; i < w->lock_count; i++)
        if (Path_IsIn(w->locks[i].path, path) && (w->now.lock[i] != Own_AsBefore || w->locks[i].is_callers))
            is |= lock_now(w, i);
    if (is_held_by_caller(w, path))
        is = is ? is : Own_Held;
    return is & Own_Held ? is : 0;
}

internal void say_lock(Walk *w, CXCursor at, String8 what) {
    say_rule(w, clang_getCursorLocation(at), "lock", what);
}

internal void use_lock(Walk *w, CXCursor arg, SigLock lock, String8 function) {
    Arena *arena = w->l->arena;
    String8 path = Path_Of(w->l, arg);
    if (!path.size) {
        say_lock(
            w, arg,
            Str8F(arena, "'%.*s' must be given a lock by its name, or cbelt can't follow it", Str8Expand(function)));
        return;
    }
    if (lock == SigLock_Locked) {
        u8 is = held_in(w, path);
        if (is != Own_Held)
            say_lock(w, arg,
                     Str8F(arena, "'%.*s' must be called with the lock in '%.*s' held, and it %s", Str8Expand(function),
                           Str8Expand(path), is ? "may not be" : "is not"));
        return;
    }
    u8 *is = lock_state(w, arg, path);
    if (!is) {
        say_lock(w, arg, Str8F(arena, "more than %d locks in one function, too many to follow", LOCK_MAX));
        return;
    }
    u8 now = lock_now(w, (u32)(is - w->now.lock));
    b32 is_held = now & Own_Held;
    if (lock == SigLock_Locks) {
        if (is_held)
            say_lock(w, arg,
                     Str8F(arena, "'%.*s' %s held already: this waits for itself", Str8Expand(path),
                           now & Own_Never ? "may be" : "is"));
        *is = Own_Held;
        return;
    }
    if (!is_held)
        say_lock(w, arg, Str8F(arena, "'%.*s' is given back, and is not held", Str8Expand(path)));
    else if (now & Own_Never)
        say_lock(w, arg, Str8F(arena, "'%.*s' is given back, and may not be held", Str8Expand(path)));
    *is = Own_Never;
}

/* the lock in the parameter `name` is as its word in the signature says: held at the
 * end, or not */
internal void leave_param_lock(Walk *w, CXSourceLocation at, String8 name, SigLock lock) {
    Arena *arena = w->l->arena;
    b32 is_done = lock == SigLock_Locked; /* nothing need be done to a lock that stays held */
    b32 is_maybe = b_false;
    for (u32 i = 0; i < w->lock_count; i++) {
        if (!Path_IsIn(w->locks[i].path, name))
            continue;
        u8 now = lock_now(w, i);
        if (lock == SigLock_Locked && (now & Own_Never))
            say_rule(w, at, "lock",
                     Str8F(arena, "returns, and the lock '%.*s' %s given back, which the caller still counts on",
                           Str8Expand(w->locks[i].path), now & Own_Held ? "may be" : "was"));
        u8 wanted = lock == SigLock_Locks ? Own_Held : Own_Never;
        is_done |= now == wanted;
        is_maybe |= (now & wanted) != 0;
    }
    if (is_done)
        return;
    char const *does = lock == SigLock_Locks ? "locks" : "unlocks";
    say_rule(w, at, "lock",
             Str8F(arena, "returns, and by the signature it %s '%.*s': %s", does, Str8Expand(name),
                   is_maybe ? "not on each way here" : "it doesn't"));
}

/* at the function's end, each lock is as its signature says */
internal void leave_locks(Walk *w, CXSourceLocation at) {
    SigType *param = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (int i = 0; param && i < clang_Cursor_getNumArguments(w->function); i++, param = param->next) {
        CXCursor named = clang_Cursor_getArgument(w->function, (unsigned)i);
        if (param->lock)
            leave_param_lock(w, at, cx_string(w->l->arena, clang_getCursorSpelling(named)), param->lock);
    }
    for (u32 i = 0; i < w->lock_count; i++) {
        String8 path = w->locks[i].path;
        u8 now = lock_now(w, i);
        if (!(now & Own_Held) || is_of_param(w, path, SigLock_Locks) || is_held_by_caller(w, path))
            continue;
        say_rule(w, at, "lock",
                 Str8F(w->l->arena, "returns, and the lock '%.*s' (line %u) %s held", Str8Expand(path),
                       w->locks[i].line, now & Own_Never ? "may still be" : "is still"));
    }
}

/* s->dur, that is under s->dur_lock */
internal void look_at_guard(Walk *w, CXCursor c) {
    Arena *arena = w->l->arena;
    CXCursor field = clang_getCursorReferenced(c);
    CXCursor record = clang_getCursorSemanticParent(field);
    String8 owner = Kind_NameOf(w->l, clang_getCursorType(record));
    SigNode *n = Kind_FindField(w->l, owner, cx_string(arena, clang_getCursorSpelling(field)));
    Children in = children_of(c);
    if (!n || !n->sig.under.size || !in.count)
        return;
    CXCursor base = strip(in.v[0]);
    /* a struct of the function's own is nobody else's yet */
    if (clang_getCursorKind(base) == CXCursor_DeclRefExpr && !is_pointer(clang_getCursorType(base)) &&
        is_local(clang_getCursorReferenced(base)))
        return;
    String8 path = Path_Of(w->l, base);
    String8 lock = path.size ? Str8Cat3(arena, path, Str8Lit("."), n->sig.under) : n->sig.under;
    u8 is = path.size ? held_in(w, lock) : 0;
    if (is != Own_Held)
        say_lock(w, c,
                 Str8F(arena, "'%.*s.%.*s' is under the lock '%.*s', which %s held here", Str8Expand(owner),
                       Str8Expand(n->sig.name), Str8Expand(lock), is ? "may not be" : "is not"));
}

/* ---- expressions ---- */

/* ArenaClear(o.arena): the arena stays, and all in it is gone */
internal void clear(Walk *w, CXCursor arg, String8 function) {
    Arena *arena = w->l->arena;
    Spot s = spot_of(w, arg);
    if (!is_spot(s)) {
        say_rule(w, clang_getCursorLocation(arg), "region",
                 Str8F(arena, "'%.*s' empties this, and it can't be seen what points into it", Str8Expand(function)));
        return;
    }
    OriginSet *ends = ends_of(w, s);
    for (OriginSet *o = ends; o; o = o->next) {
        if (o->origin->kind == Origin_Static)
            say_rule(w, clang_getCursorLocation(arg), "region",
                     Str8F(arena, "'%.*s' is static, which never ends, and '%.*s' empties it", Str8Expand(s.name),
                           Str8Expand(function)));
        if (o->origin->kind == Origin_Scope && !o->origin->fresh)
            say_rule(w, clang_getCursorLocation(arg), "region",
                     Str8F(arena,
                           "'%.*s' lies on an arena that others use, too: give it up, and '%.*s' would empty all of it",
                           Str8Expand(s.name), Str8Expand(function)));
    }
    look_at_order(w, arg, s.decl, ends, s.name);
    look_at_callers(w, arg, ends, s.name);
    end_scopes(w, s, ends, b_true, b_true);
}

/* memset(t, 0, sizeof(*t)): nothing is in it */
internal b32 zeroes(Walk *w, CXCursor c) {
    String8 name = cx_string(w->l->arena, clang_getCursorSpelling(c));
    if (!Str8Match(name, Str8Lit("__builtin_memset")) || clang_Cursor_getNumArguments(c) != 3 ||
        !is_zero(clang_Cursor_getArgument(c, 1)))
        return b_false;
    Spot s = spot_of(w, strip_casts(clang_Cursor_getArgument(c, 0)));
    if (!is_spot(s) || !owners_at(w, s))
        return b_false;
    settle(w, c, s, (Taken){ .whole = Own_Never });
    return b_true;
}

/* what HeapArray makes: IntsPush(&a, x) moves what was in a, and IntsRelease(&a)
 * frees it. a.v owns it */
internal b32 heap_array(Walk *w, CXCursor c) {
    CXCursor fn = clang_getCursorReferenced(c);
    if (clang_getCursorKind(fn) != CXCursor_FunctionDecl || !made_by_library(w->l, fn) ||
        clang_Cursor_getNumArguments(c) < 1)
        return b_false;
    String8 name = cx_string(w->l->arena, clang_getCursorSpelling(fn));
    b32 adds = Kind_IsHeapPush(name, clang_Cursor_getNumArguments(c));
    b32 frees = Str8Match(Str8Suffix(name, 7), Str8Lit("Release"));
    if (!adds && !frees)
        return b_false;
    for (int i = 0; i < clang_Cursor_getNumArguments(c); i++)
        part(w, clang_Cursor_getArgument(c, (unsigned)i));
    look_at_push(w, c);
    CXCursor arg = clang_Cursor_getArgument(c, 0);
    Spot s = spot_of(w, arg);
    if (!is_spot(s)) {
        say(w, arg, Str8Lit("it can't be seen which array this is"));
        return b_true;
    }
    if (!owners_at(w, s)) {
        String8 type = Kind_NameBehind(w->l, clang_getCursorType(arg));
        say(w, arg,
            Str8F(w->l->arena, "'%.*s' owns what is in it, and doesn't say so: %.*s.v : own T ptr 'r option",
                  Str8Expand(type), Str8Expand(type)));
        return b_true;
    }
    clear(w, arg, name);
    for (u32 i = 0; i < w->owner_count; i++)
        if (is_at(&w->owners[i], s))
            set_now(w, &w->owners[i], adds ? Own_Held : Own_Never);
    SigNode *v = Kind_FindField(w->l, Kind_NameBehind(w->l, clang_getCursorType(arg)), Str8Lit("v"));
    String8 path = s.path.size ? Str8Cat2(w->l->arena, s.path, Str8Lit(".v")) : Str8Lit("v");
    set_pointer(w, (Spot){ .decl = s.decl, .path = path, .field = v }, adds ? Ptr_There : Ptr_None);
    return b_true;
}

internal void call(Walk *w, CXCursor c) {
    if (zeroes(w, c) || heap_array(w, c))
        return;
    Arena *arena = w->l->arena;
    SigNode *sig = called(w, c);
    CursorList parts = parts_of(w, c);
    if (!sig && parts.count)
        expression(w, parts.v[0]); /* the function may be an expression, too */
    SigType *param = sig ? sig->sig.type->params : 0;
    int count = clang_Cursor_getNumArguments(c);
    /* all are looked at before any is given away */
    for (int i = 0; i < count; i++) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        b32 is_own = param && param->own;
        param = param ? param->next : 0;
        if (!is_own || !is_spot(spot_of(w, arg)))
            expression(w, is_own && makes_owned(w, arg) ? strip_casts(arg) : arg);
        look_at_arenas(w, arg);
    }
    look_at_null_args(w, c, sig);
    look_at_push(w, c);
    forget_args(w, c, sig);
    param = sig ? sig->sig.type->params : 0;
    for (int i = 0; i < count && param; i++, param = param->next)
        if (param->lock)
            use_lock(w, clang_Cursor_getArgument(c, (unsigned)i), param->lock, sig->sig.name);
    param = sig ? sig->sig.type->params : 0;
    for (int i = 0; i < count && param; i++, param = param->next) {
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        Num n = num_from_sig(w, param);
        b32 is_nothing = param->kind == SigType_Option && (n.type ? is_none_written(arg, n) : is_zero(arg));
        if (param->clears && !is_nothing)
            clear(w, arg, sig->sig.name);
        if (!param->own)
            continue;
        Spot from = spot_of(w, arg);
        String8 to = Str8F(arena, "'%.*s'", Str8Expand(sig->sig.name));
        if (is_spot(from))
            give_to_call(w, arg, from, to, !Kind_HeadOf(param).size, param->kind == SigType_Option);
        else if (!makes_owned(w, arg) && !is_nothing)
            say(w, arg, Str8F(arena, "%.*s takes what is its own, and it can't be seen who owns this", Str8Expand(to)));
    }
    SigType *result = sig ? sig->sig.type->inner : 0;
    String8 name = cx_string(arena, clang_getCursorSpelling(clang_getCursorReferenced(c)));
    b32 ends = Str8Match(name, Str8Lit("__builtin_trap")) || Str8Match(name, Str8Lit("__builtin_unreachable"));
    if (ends || (result && result->kind == SigType_Name && Str8Match(result->name, Str8Lit("never"))))
        w->now.reached = b_false;
}

/* made, and nobody has it */
internal void dropped(Walk *w, CXCursor c) {
    SigNode *sig = called(w, strip(c));
    say(w, c,
        Str8F(w->l->arena, "what '%.*s' makes must be given up, and nothing holds it", Str8Expand(sig->sig.name)));
}

internal void part(Walk *w, CXCursor c) {
    if (makes_owned(w, c)) {
        c = strip_casts(c);
        dropped(w, c);
    }
    expression(w, c);
}

/* c, asked whether it is true. A pointer is only compared with 0 */
internal void asked(Walk *w, CXCursor c) {
    CXCursor bare = strip(c);
    if (!clang_Cursor_isNull(variable_in(bare)) && is_pointer(clang_getCursorType(bare)))
        use(w, bare, spot_of(w, bare), b_false);
    else if (clang_getCursorKind(bare) == CXCursor_UnaryOperator &&
             clang_getCursorUnaryOperatorKind(bare) == CXUnaryOperator_LNot)
        asked(w, children_of(bare).v[0]);
    else
        part(w, c);
}

/* c, where `condition` came out as is_true; or nothing */
internal void either_way(Walk *w, CXCursor condition, b32 is_true, CXCursor c) {
    State before = w->now;
    refine(w, condition, is_true);
    asked(w, c);
    merge(&w->now, &before);
}

/* s.count, of a variable s: a copy in the variable itself, there when what s
 * points to is gone. Null: it is no such thing */
internal CXCursor value_in_variable(Walk *w, CXCursor c) {
    CXCursor none = clang_getNullCursor();
    if (Kind_LivesSomewhere(w->l, clang_getCursorType(c)))
        return none;
    while (clang_getCursorKind(c) == CXCursor_MemberRefExpr) {
        Children in = children_of(c);
        if (!in.count || is_pointer(clang_getCursorType(in.v[0])))
            return none;
        c = strip(in.v[0]);
    }
    return clang_getCursorKind(c) == CXCursor_DeclRefExpr ? c : none;
}

/* a->b->c: what is gone through to get there, a and a->b */
internal void look_at_way(Walk *w, CXCursor c) {
    c = strip(c);
    for (Children in = children_of(c); in.count; in = children_of(c)) {
        c = strip(in.v[0]);
        if (clang_getCursorKind(c) == CXCursor_MemberRefExpr)
            look_at_guard(w, c);
        look_at_deref(w, c, clang_getCursorKind(c));
    }
    look_at_view(w, c);
}

/* parts: the place, and the value */
internal void assign(Walk *w, CursorList parts) {
    CXCursor to = variable_in(parts.v[0]);
    Spot target = spot_of(w, parts.v[0]);
    b32 is_field = target.path.size && Kind_IsOwn(target.field);
    if (!clang_Cursor_isNull(to))
        note_loan(w, to, parts.v[1]);
    b32 is_behind = clang_getCursorKind(strip(parts.v[0])) == CXCursor_UnaryOperator && is_spot(target);
    if (is_behind && owns_fields(w, target)) { /* *t = (T){ 0 }: t itself is as it was */
        Taken t = take_value(w, parts.v[1], b_true, target.name);
        Owner *self = self_at(w, target);
        u8 before = self ? own_now(w, self) : 0;
        if (self)
            set_now(w, self, Own_Never);
        settle(w, parts.v[1], target, t);
        if (self)
            set_now(w, self, before);
        return;
    }
    if (is_field) {
        look_at_deref(w, strip(parts.v[0]), CXCursor_MemberRefExpr);
        look_at_way(w, parts.v[0]);
    }
    OriginSet *points = origins_now(w, parts.v[1]);
    if ((is_field || !clang_Cursor_isNull(to)) && put(w, parts.v[1], target)) {
        if (!is_field)
            revive(w, to, points);
        return;
    }
    Spot from = spot_of(w, parts.v[1]);
    CXType type = clang_getCanonicalType(clang_getCursorType(parts.v[0]));
    b32 looks = type.kind == CXType_Pointer && clang_isConstQualifiedType(clang_getPointeeType(type));
    if (!looks && !clang_Cursor_isNull(variable_in(parts.v[1])) && holds_any(w, from))
        say(w, parts.v[1], Str8F(w->l->arena, "'%.*s' is kept where cbelt can't follow it", Str8Expand(from.name)));
    part(w, parts.v[1]);
    if (clang_Cursor_isNull(to))
        expression(w, parts.v[0]);
    else
        revive(w, to, points);
}

internal b32 changes_in_place(CXCursor c, enum CXCursorKind k) {
    if (k == CXCursor_CompoundAssignOperator)
        return b_true;
    if (k != CXCursor_UnaryOperator)
        return b_false;
    enum CXUnaryOperatorKind op = clang_getCursorUnaryOperatorKind(c);
    return op == CXUnaryOperator_PostInc || op == CXUnaryOperator_PostDec || op == CXUnaryOperator_PreInc ||
           op == CXUnaryOperator_PreDec;
}

/* v[n], n + 1, n++, { n }: n must be a number */
internal void look_at_number(Walk *w, CXCursor c, enum CXCursorKind k) {
    if (!w->has_none)
        return;
    Children in = children_of(c);
    if (k == CXCursor_InitListExpr)
        look_at_list(w, c);
    if (k == CXCursor_ArraySubscriptExpr && in.count == 2)
        look_at_none(w, in.v[1], (Num){ 0 }, Str8Lit(", and is an index"));
    enum CXBinaryOperatorKind op = k == CXCursor_BinaryOperator ? clang_getCursorBinaryOperatorKind(c) : 0;
    b32 counts = op == CXBinaryOperator_Add || op == CXBinaryOperator_Sub;
    if (in.count == 2 && counts && !is_written_number(c)) {
        look_at_none(w, in.v[0], (Num){ 0 }, Str8Lit(", and is counted with"));
        look_at_none(w, in.v[1], (Num){ 0 }, Str8Lit(", and is counted with"));
    }
    if (changes_in_place(c, k))
        look_at_none(w, in.v[0], (Num){ 0 }, Str8Lit(", and is counted with"));
}

internal void expression(Walk *w, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    CXCursor variable = k == CXCursor_MemberRefExpr ? value_in_variable(w, c) : clang_getNullCursor();
    if (k == CXCursor_UnaryExpr) /* sizeof: it isn't evaluated */
        return;
    if (k == CXCursor_MemberRefExpr)
        look_at_guard(w, c);
    look_at_deref(w, c, k);
    look_at_number(w, c, k);
    if (k == CXCursor_UnaryOperator && clang_getCursorUnaryOperatorKind(c) == CXUnaryOperator_AddrOf) {
        Spot out = spot_of(w, c); /* &p: whoever has that may put something in it (an atomic exchange) */
        if (is_spot(out) && (is_pointer(clang_getPointeeType(clang_getCanonicalType(clang_getCursorType(c)))) ||
                             num_of(w, children_of(c).v[0]).type))
            set_pointer(w, out, Ptr_There);
        if (is_spot(out))
            expose(w, out.decl);
    }
    if (changes_in_place(c, k)) { /* n++, n -= 2 */
        CXCursor changed = variable_in(children_of(c).v[0]);
        if (!clang_Cursor_isNull(changed))
            cut_links(w, changed, b_true);
    }
    Spot spot = spot_of(w, c);
    if (!clang_Cursor_isNull(variable)) {
        use(w, variable, spot, b_true);
        return;
    }
    if (k == CXCursor_MemberRefExpr && is_spot(spot)) { /* ix->nodes: the other fields are no matter */
        use(w, c, spot, b_true);
        look_at_way(w, c);
        return;
    }
    if (k == CXCursor_CallExpr) {
        call(w, c);
        return;
    }
    if (k == CXCursor_DeclRefExpr) {
        if (is_spot(spot))
            use(w, c, spot, b_true);
        look_at_view(w, c);
        return;
    }
    if (k == CXCursor_StmtExpr) {
        CursorList inside = parts_of(w, c);
        for (u32 i = 0; i < inside.count; i++)
            statement(w, inside.v[i]);
        return;
    }
    CursorList parts = parts_of(w, c);
    enum CXBinaryOperatorKind op = k == CXCursor_BinaryOperator ? clang_getCursorBinaryOperatorKind(c) : 0;
    if (parts.count == 2 && op == CXBinaryOperator_Assign) {
        Num n = num_of(w, parts.v[0]);
        u8 is = is_pointer(clang_getCursorType(parts.v[0])) ? null_of(w, parts.v[1])
                : n.type                                    ? none_of(w, parts.v[1], n)
                                                            : 0;
        look_at_none_put(w, parts.v[0], parts.v[1]);
        assign(w, parts);
        CXCursor to = variable_in(parts.v[0]);
        if (!clang_Cursor_isNull(to))
            note_links(w, to, parts.v[1]);
        note_written(w, parts.v[0], is);
        return;
    }
    if (parts.count == 2 && (op == CXBinaryOperator_LAnd || op == CXBinaryOperator_LOr)) {
        asked(w, parts.v[0]);
        either_way(w, parts.v[0], op == CXBinaryOperator_LAnd, parts.v[1]);
        return;
    }
    if (parts.count == 3 && k == CXCursor_ConditionalOperator) {
        asked(w, parts.v[0]);
        State before = w->now;
        refine(w, parts.v[0], b_true);
        part(w, parts.v[1]);
        State yes = w->now;
        w->now = before;
        refine(w, parts.v[0], b_false);
        part(w, parts.v[2]);
        merge(&w->now, &yes);
        return;
    }
    b32 is_same = k == CXCursor_ParenExpr || k == CXCursor_UnexposedExpr;
    for (u32 i = 0; i < parts.count; i++) {
        if (clang_isExpression(clang_getCursorKind(parts.v[i])) && !is_same)
            part(w, parts.v[i]);
        else
            expression(w, parts.v[i]);
    }
}

/* ---- statements ---- */

internal void declaration(Walk *w, CXCursor c) {
    CursorList decls = parts_of(w, c);
    for (u32 i = 0; i < decls.count; i++) {
        CXCursor decl = decls.v[i];
        if (clang_getCursorKind(decl) != CXCursor_VarDecl)
            continue;
        CXCursor value = clang_Cursor_getVarDeclInitializer(decl);
        Declared *d = PushStruct(w->l->arena, Declared);
        *d = (Declared){ .next = w->declared, .decl = decl, .depth = w->depth };
        w->declared = d;
        if (clang_Cursor_isNull(value))
            revive(w, decl, 0), cut_links(w, decl, b_false); /* nothing is in it yet */
        if (clang_Cursor_isNull(value))
            continue;
        Spot to = { .decl = decl, .name = cx_string(w->l->arena, clang_getCursorSpelling(decl)) };
        Ty *type = type_of_variable(w, decl);
        Num n = w->has_none && type ? num_from_type(w, type) : (Num){ 0 };
        u8 is = is_pointer(clang_getCursorType(decl)) ? null_of(w, value) : n.type ? none_of(w, value, n) : 0;
        if (is_local(decl))
            note_loan(w, decl, value);
        OriginSet *points = origins_now(w, value);
        if (!is_local(decl) || !put(w, value, to))
            part(w, value);
        revive(w, decl, points);
        note_links(w, decl, value);
        if (is_local(decl)) {
            forget_pointers(w, to);
            if (is)
                set_pointer(w, to, is);
        }
    }
}

internal void block(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    w->depth++;
    for (u32 i = 0; i < parts.count; i++)
        statement(w, parts.v[i]);
    w->depth--;
    leave(w, brace_of(w, c), w->depth, "the block ends, and");
}

typedef struct {
    CXCursor init, condition, step, body; /* null: there is none */
    b32 step_first;                       /* do: the body before the condition */
} LoopParts;

/* for (init; condition; step) body: clang leaves out those that aren't there,
 * so which is which is told by the semicolons */
internal LoopParts for_parts(Walk *w, CXCursor c) {
    CXCursor none = clang_getNullCursor();
    LoopParts loop = { none, none, none, none, b_false };
    CursorList parts = parts_of(w, c);
    if (!parts.count)
        return loop;
    loop.body = parts.v[parts.count - 1];

    u32 semicolons[2] = { 0 };
    u32 found = 0;
    i32 nested = 0;
    CXToken *toks = 0;
    unsigned count = 0;
    clang_tokenize(w->l->tu, clang_getCursorExtent(c), &toks, &count);
    for (unsigned i = 0; i < count && found < 2; i++) {
        String8 s = cx_string(w->l->arena, clang_getTokenSpelling(w->l->tu, toks[i]));
        if (clang_getTokenKind(toks[i]) != CXToken_Punctuation || s.size != 1)
            continue;
        nested += s.str[0] == '(' || s.str[0] == '{';
        nested -= s.str[0] == ')' || s.str[0] == '}';
        if (s.str[0] == ';' && nested == 1)
            semicolons[found++] = offset_of(clang_getTokenLocation(w->l->tu, toks[i]));
    }
    clang_disposeTokens(w->l->tu, toks, count);

    for (u32 i = 0; i + 1 < parts.count; i++) {
        u32 at = offset_of(clang_getRangeStart(clang_getCursorExtent(parts.v[i])));
        if (at < semicolons[0])
            loop.init = parts.v[i];
        else if (at < semicolons[1])
            loop.condition = parts.v[i];
        else
            loop.step = parts.v[i];
    }
    return loop;
}

/* while (1), for (;;): only break leaves it */
internal b32 is_always(CXCursor condition) {
    if (clang_Cursor_isNull(condition))
        return b_true;
    condition = strip(condition);
    if (clang_getCursorKind(condition) != CXCursor_IntegerLiteral)
        return b_false;
    return !is_zero(condition);
}

/* once around; what leaves by the condition is in *out */
internal void loop_round(Walk *w, LoopParts *parts, State *out) {
    if (!parts->step_first && !clang_Cursor_isNull(parts->condition))
        asked(w, parts->condition);
    if (!parts->step_first && !is_always(parts->condition)) {
        State before = w->now;
        refine(w, parts->condition, b_false);
        merge(out, &w->now);
        w->now = before;
        refine(w, parts->condition, b_true);
    }
    statement(w, parts->body);
    merge(&w->now, &w->loop->at_continue);
    if (!clang_Cursor_isNull(parts->step))
        part(w, parts->step);
    if (parts->step_first) {
        asked(w, parts->condition);
        b32 is_once = is_zero(parts->condition); /* do { } while (0) */
        if (!is_always(parts->condition))
            merge(out, &w->now);
        if (is_once)
            w->now.reached = b_false;
    }
}

internal void loop(Walk *w, LoopParts parts) {
    w->depth++;
    if (!clang_Cursor_isNull(parts.init))
        statement(w, parts.init);
    Loop here = { .outer = w->loop, .depth = w->depth };
    b32 was_quiet = w->quiet;
    State head = w->now;
    w->loop = &here;
    w->quiet = b_true;
    for (;;) {
        State out = { 0 };
        here.at_break = here.at_continue = out;
        w->now = head;
        loop_round(w, &parts, &out);
        State again = head;
        merge(&again, &w->now);
        if (same_state(&again, &head))
            break;
        head = again;
    }
    /* once more, with all that may be true at its head */
    State out = { 0 };
    here.at_break = here.at_continue = out;
    w->quiet = was_quiet;
    w->now = head;
    loop_round(w, &parts, &out);
    merge(&out, &here.at_break);
    w->loop = here.outer;
    w->now = out;
    w->depth--;
    if (!clang_Cursor_isNull(parts.init))
        leave(w, clang_getCursorLocation(parts.init), w->depth, "the loop ends, and");
}

internal void switch_cases(Walk *w, CXCursor c, State const *in, b32 *has_default) {
    enum CXCursorKind k = clang_getCursorKind(c);
    if (k != CXCursor_CaseStmt && k != CXCursor_DefaultStmt) {
        statement(w, c);
        return;
    }
    *has_default |= k == CXCursor_DefaultStmt;
    merge(&w->now, in);
    CursorList parts = parts_of(w, c);
    if (parts.count)
        switch_cases(w, parts.v[parts.count - 1], in, has_default);
}

internal void switch_statement(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    if (parts.count < 2)
        return;
    part(w, parts.v[0]);
    State in = w->now;
    Loop here = { .outer = w->loop, .depth = w->depth, .is_switch = b_true };
    w->loop = &here;
    w->now = (State){ 0 };
    b32 has_default = b_false;
    CursorList cases = parts_of(w, parts.v[parts.count - 1]);
    w->depth++;
    for (u32 i = 0; i < cases.count; i++)
        switch_cases(w, cases.v[i], &in, &has_default);
    w->depth--;
    leave(w, clang_getCursorLocation(c), w->depth, "the switch ends, and");
    merge(&w->now, &here.at_break);
    if (!has_default)
        merge(&w->now, &in);
    w->loop = here.outer;
}

internal void jump(Walk *w, CXCursor c, b32 is_continue) {
    Loop *to = w->loop;
    while (to && is_continue && to->is_switch)
        to = to->outer;
    if (to) {
        leave(w, clang_getCursorLocation(c), to->depth, is_continue ? "the round ends, and" : "the loop is left, and");
        merge(is_continue ? &to->at_continue : &to->at_break, &w->now);
    }
    w->now.reached = b_false;
}

/* may the field at `path` of what c is be empty? */
internal b32 is_option_in(Walk *w, CXCursor c, String8 path) {
    CXType type = clang_getCursorType(strip_casts(c)); /* the result may be a void * */
    OwnFields fields = { 0 };
    own_fields(w, Kind_NameBehind(w->l, type), (String8){ 0 }, &fields);
    for (u32 i = 0; i < fields.count; i++)
        if (Str8Match(fields.v[i], path))
            return fields.is_option[i];
    return b_false;
}

internal void return_statement(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    b32 gives = w->sig && !w->sig->sig.error.size && w->sig->sig.type->inner->own;
    if (parts.count) {
        CXCursor value = parts.v[0];
        if (w->sig && !w->sig->sig.error.size && is_ptr_sig(w->sig->sig.type->inner))
            look_at_null(w, value, Str8Lit(", and the result must not be: option, if it may"));
        Num n = w->sig && !w->sig->sig.error.size ? num_from_sig(w, w->sig->sig.type->inner) : (Num){ 0 };
        if (n.type && !n.is_option)
            look_at_none(w, value, n, Str8Lit(", and the result must not be: option, if it may"));
        Taken t = { 0 };
        if (gives && is_none_written(value, n))
            t.whole = Own_Never;
        else if (gives)
            t = take_value(w, value, b_true, Str8Lit("the result"));
        b32 is_seen = t.whole || t.by_field;
        if (!is_seen)
            part(w, value);
        b32 is_none = is_seen && !t.by_field && (t.whole & Own_Never);
        if (gives && (!is_seen || (is_none && w->sig->sig.type->inner->kind != SigType_Option)))
            say(w, value, Str8Lit("the result is own, and it can't be seen who owns this"));
        for (u32 i = 0; i < t.paths.count; i++)
            if (t.by_field && t.is[i] == Own_Never && !is_option_in(w, value, t.paths.v[i]))
                say(w, value,
                    Str8F(w->l->arena, "the result is own, and there is nothing in its '%.*s'",
                          Str8Expand(t.paths.v[i])));
    }
    leave_locks(w, clang_getCursorLocation(c));
    leave_lent(w, clang_getCursorLocation(c), clang_getNullCursor());
    leave(w, clang_getCursorLocation(c), 0, "returns, and");
    w->now.reached = b_false;
}

internal void if_statement(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    if (parts.count < 2)
        return;
    asked(w, parts.v[0]);
    State before = w->now;
    w->depth++; /* a branch without braces is a block, too */
    refine(w, parts.v[0], b_true);
    statement(w, parts.v[1]);
    State yes = w->now;
    w->now = before;
    refine(w, parts.v[0], b_false);
    if (parts.count > 2)
        statement(w, parts.v[2]);
    w->depth--;
    merge(&w->now, &yes);
}

internal void statement(Walk *w, CXCursor c) {
    CXCursor none = clang_getNullCursor();
    switch ((int)clang_getCursorKind(c)) {
    case CXCursor_CompoundStmt:
        block(w, c);
        break;
    case CXCursor_DeclStmt:
        declaration(w, c);
        break;
    case CXCursor_IfStmt:
        if_statement(w, c);
        break;
    case CXCursor_ForStmt:
        loop(w, for_parts(w, c));
        break;
    case CXCursor_WhileStmt: {
        CursorList p = parts_of(w, c);
        if (p.count == 2)
            loop(w, (LoopParts){ none, p.v[0], none, p.v[1], b_false });
    } break;
    case CXCursor_DoStmt: {
        CursorList p = parts_of(w, c);
        if (p.count == 2)
            loop(w, (LoopParts){ none, p.v[1], none, p.v[0], b_true });
    } break;
    case CXCursor_SwitchStmt:
        switch_statement(w, c);
        break;
    case CXCursor_BreakStmt:
        jump(w, c, b_false);
        break;
    case CXCursor_ContinueStmt:
        jump(w, c, b_true);
        break;
    case CXCursor_ReturnStmt:
        return_statement(w, c);
        break;
    default:
        part(w, c);
        break;
    }
}

/* ---- functions ---- */

/* the function's variables that point somewhere that may end */
internal void take_views(Walk *w, Arena *arena) {
    w->views = PushArray(arena, View, VIEW_MAX);
    for (Variable *v = w->facts->variables; v; v = v->next) {
        CXCursor parent = clang_getCanonicalCursor(clang_getCursorSemanticParent(v->decl));
        if (!clang_equalCursors(parent, clang_getCanonicalCursor(w->function)))
            continue;
        OriginSet *origins = 0;
        Solve_OriginsIn(w->facts->solver, v->type, &origins);
        b32 may_end = b_false;
        for (OriginSet *o = origins; o; o = o->next)
            may_end |= o->origin->kind == Origin_Scope || o->origin->kind == Origin_Param;
        if (!may_end)
            continue;
        if (w->view_count == VIEW_MAX) {
            say(w, v->decl,
                Str8F(w->l->arena, "more than %d variables that point somewhere, too many to follow", VIEW_MAX));
            return;
        }
        View *view = &w->views[w->view_count++];
        view->decl = v->decl;
        view->name = cx_string(w->l->arena, clang_getCursorSpelling(v->decl));
        view->origins = origins;
        CXType type = clang_getCursorType(v->decl);
        OwnFields fields = { 0 };
        own_fields(w, Kind_NameBehind(w->l, type), (String8){ 0 }, &fields);
        view->has_own = fields.count != 0;
        view->type = Kind_NameBehind(w->l, type);
        view->is_arena = is_pointer(type) && Str8Match(Kind_NameBehind(w->l, type), Str8Lit("Arena"));
    }
}

internal void check_ways(Lint *l, BrandFacts *facts, CXCursor fn) {
    ArenaTemp t = ScratchGet(&l->arena, 1);
    Walk *w = PushStruct(t.arena, Walk);
    w->l = l;
    w->facts = facts;
    w->function = fn;
    w->name = cx_string(l->arena, clang_getCursorSpelling(fn));
    w->sig = find_sig(l, w->name);
    for (SigNode *n = l->sigs; n && !w->has_none; n = n->next)
        w->has_none = n->sig.none.size != 0;
    w->now.reached = b_true;
    memset(w->now.of, Own_AsBefore, sizeof(w->now.of));
    memset(w->now.view, View_Good, sizeof(w->now.view));
    memset(w->now.lock, Own_AsBefore, sizeof(w->now.lock));
    memset(w->now.ptr, Ptr_AsBefore, sizeof(w->now.ptr));
    take_views(w, t.arena);
    w->depth = 1;
    SigType *param = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (int i = 0; param && i < clang_Cursor_getNumArguments(fn); i++, param = param->next) {
        Spot s = { .decl = clang_Cursor_getArgument(fn, (unsigned)i) };
        if (!param->own || !owners_in(w, s.decl))
            continue;
        for (u32 k = 0; k < w->owner_count; k++) {
            Owner *o = &w->owners[k];
            if (!is_at(o, s))
                continue;
            b32 may_be_none = param->kind == SigType_Option || (o->path.size && o->is_option);
            set_now(w, o, may_be_none ? Own_Held | Own_Never : Own_Held);
        }
    }
    CursorList parts = parts_of(w, fn);
    if (parts.count) {
        statement(w, parts.v[parts.count - 1]);
        leave_locks(w, brace_of(w, parts.v[parts.count - 1]));
        leave_lent(w, brace_of(w, parts.v[parts.count - 1]), clang_getNullCursor());
        leave(w, clang_getCursorLocation(fn), 0, "the function ends, and");
    }
    ScratchRelease(t);
}

internal enum CXChildVisitResult look_function(CXCursor c, CXCursor parent, CXClientData data) {
    Unused(parent);
    BrandFacts *facts = data;
    Lint *l = facts->solver->l;
    Place p = place_of(l, clang_getCursorLocation(c));
    b32 is_ours = p.file && p.file->opted && clang_getCursorKind(c) == CXCursor_FunctionDecl;
    if (is_ours && clang_isCursorDefinition(c) && !made_by_library(l, c))
        check_ways(l, facts, c);
    return CXChildVisit_Continue;
}

void Own_Check(Lint *l, BrandFacts facts) {
    clang_visitChildren(clang_getTranslationUnitCursor(l->tu), look_function, &facts);
}
