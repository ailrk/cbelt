/*
 * Follows each way through a function (own.h).
 *
 * For each local variable that owns something, what may be true of it here:
 * it holds it, it has given it up, or it never had it. Where two ways meet,
 * both are possible. A loop is walked until nothing new becomes possible, and
 * only then is anything said.
 *
 * Something owned is made by a call whose result is `own`, and given up by
 * going to a parameter that is `own`, to another variable, or out by return.
 */
#include "own.h"
#include "kind.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#define OWN_MAX  64  /* variables that own something, in one function */
#define VIEW_MAX 256 /* variables that point somewhere */
#define LOCK_MAX 16  /* locks one function takes */

enum {
    View_Good = 1 << 0,
    View_Dead = 1 << 1, /* what it points to is gone */
};

/* a variable, and all it may point into */
typedef struct {
    CXCursor decl;
    String8 name;
    OriginSet *origins;
} View;

enum {
    Own_Never = 1 << 0,
    Own_Held = 1 << 1,
    Own_Gone = 1 << 2,
    Own_AsBefore = 1 << 3, /* a lock not touched yet: as it was when the function began */
};

/* a lock, by how it is written: r.packs.lock, for &r->packs.lock */
typedef struct {
    String8 path;
    u32 line;
    b32 is_callers; /* it was held when the function began */
} Lock;

typedef struct {
    CXCursor decl;
    String8 name;
    u32 depth;         /* of the block it is in */
    OriginSet *scopes; /* that end when it is given up */
} Owner;

/* what may be true at one place */
typedef struct {
    b32 reached;
    u8 of[OWN_MAX];    /* Own_..., by owner */
    u8 view[VIEW_MAX]; /* View_..., by view */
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
    Owner owners[OWN_MAX];
    u32 owner_count;
    Lock locks[LOCK_MAX];
    u32 lock_count;
    u32 depth;
    b32 quiet; /* a loop's first rounds: not all is known yet */
    Loop *loop;
    State now;
} Walk;

typedef struct {
    CXCursor *v;
    u32 count, cap;
    Arena *arena;
} CursorList;

internal void statement(Walk *w, CXCursor c);
internal void expression(Walk *w, CXCursor c);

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
    for (u32 i = 0; i < VIEW_MAX; i++)
        into->view[i] |= from->view[i];
    for (u32 i = 0; i < LOCK_MAX; i++)
        into->lock[i] |= from->lock[i];
}

internal b32 same_state(State const *a, State const *b) {
    return a->reached == b->reached && MemMatch(a->of, b->of, sizeof(a->of)) &&
           MemMatch(a->view, b->view, sizeof(a->view)) && MemMatch(a->lock, b->lock, sizeof(a->lock));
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

internal Owner *owner_of(Walk *w, CXCursor decl) {
    for (u32 i = 0; i < w->owner_count; i++)
        if (clang_equalCursors(w->owners[i].decl, decl))
            return &w->owners[i];
    return 0;
}

internal u32 index_of(Walk *w, Owner *o) {
    return (u32)(o - w->owners);
}

internal b32 is_local(CXCursor decl) {
    enum CXCursorKind k = clang_getCursorKind(decl);
    CXCursor parent = clang_getCursorSemanticParent(decl);
    b32 is_static = clang_Cursor_getStorageClass(decl) == CX_SC_Static;
    return k == CXCursor_ParmDecl ||
           (k == CXCursor_VarDecl && clang_getCursorKind(parent) == CXCursor_FunctionDecl && !is_static);
}

/* 0: there are too many to follow, which is told */
internal Owner *new_owner(Walk *w, CXCursor decl) {
    Owner *o = owner_of(w, decl);
    if (o)
        return o;
    if (w->owner_count == OWN_MAX) {
        say(w, decl, Str8F(w->l->arena, "more than %d variables that own something, too many to follow", OWN_MAX));
        return 0;
    }
    o = &w->owners[w->owner_count++];
    o->decl = decl;
    o->name = cx_string(w->l->arena, clang_getCursorSpelling(decl));
    o->depth = w->depth;
    for (Variable *v = w->facts->variables; v; v = v->next)
        if (clang_equalCursors(v->decl, clang_getCanonicalCursor(decl)))
            Solve_OriginsIn(w->facts->solver, v->type, &o->scopes);
    return o;
}

/* ---- what points where ---- */

internal View *view_of(Walk *w, CXCursor decl) {
    decl = clang_getCanonicalCursor(decl);
    for (u32 i = 0; i < w->view_count; i++)
        if (clang_equalCursors(w->views[i].decl, decl))
            return &w->views[i];
    return 0;
}

/* something new is in it */
internal void revive(Walk *w, CXCursor decl) {
    View *v = view_of(w, decl);
    if (v)
        w->now.view[v - w->views] = View_Good;
}

internal b32 dies(OriginSet *origins, OriginSet *gone) {
    for (OriginSet *g = gone; g; g = g->next) {
        b32 ends = g->origin->kind == Origin_Scope || g->origin->kind == Origin_Param;
        for (OriginSet *o = origins; ends && o; o = o->next)
            if (Region_DiesWith(o->origin, g->origin))
                return b_true;
    }
    return b_false;
}

/* a scope ends: all that points into it is dead until something new is put there */
internal void end_scope(Walk *w, Owner *o) {
    for (u32 i = 0; i < w->view_count; i++) {
        b32 is_itself = clang_equalCursors(w->views[i].decl, clang_getCanonicalCursor(o->decl));
        if (!is_itself && dies(w->views[i].origins, o->scopes))
            w->now.view[i] = View_Dead;
    }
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
    if (other->kind == Origin_Static || (scope->scratch && other->no_scratch))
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
                        "gone with it. Give it to ScratchGet as a conflict",
                        Str8Expand(name));
        say_rule(w, clang_getCursorLocation(use->arg), "region", what);
    }
}

internal void look_at_arenas(Walk *w, CXCursor arg) {
    for (ArenaUse *use = w->facts->uses; use; use = use->next) {
        if (!clang_equalCursors(use->arg, arg))
            continue;
        for (u32 i = 0; i < w->owner_count; i++) {
            Owner *o = &w->owners[i];
            for (OriginSet *s = o->scopes; s && (w->now.of[i] & Own_Held); s = s->next)
                if (s->origin->kind == Origin_Scope)
                    look_at_use(w, use, o, s->origin);
        }
    }
}

/* one scope ends, and a later one is open that may lie on top of it */
internal void look_at_order(Walk *w, CXCursor c, Owner *ends) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        if (o == ends || !(w->now.of[i] & Own_Held))
            continue;
        for (OriginSet *later = o->scopes; later; later = later->next)
            for (OriginSet *s = ends->scopes; s; s = s->next)
                if (later->origin->kind == Origin_Scope && s->origin->kind == Origin_Scope &&
                    later->origin->order > s->origin->order && !is_apart(w, later->origin, s->origin))
                    say_rule(w, clang_getCursorLocation(c), "region",
                             Str8F(w->l->arena, "'%.*s' may lie on top of '%.*s', and must be given up first",
                                   Str8Expand(o->name), Str8Expand(ends->name)));
    }
}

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
    c = strip(c);
    SigNode *sig = clang_getCursorKind(c) == CXCursor_CallExpr ? called(w, c) : 0;
    return sig && sig->sig.type->inner->own;
}

internal void use(Walk *w, CXCursor c, Owner *o) {
    u8 is = w->now.of[index_of(w, o)];
    if (is & Own_Gone)
        say(w, c,
            Str8F(w->l->arena,
                  is == Own_Gone ? "'%.*s' is used after it was given up" : "'%.*s' may have been given up already",
                  Str8Expand(o->name)));
}

/* the variable's thing goes to somebody else */
internal void give(Walk *w, CXCursor c, CXCursor decl, String8 to) {
    Arena *arena = w->l->arena;
    Owner *o = owner_of(w, decl);
    String8 name = cx_string(arena, clang_getCursorSpelling(decl));
    if (!o) {
        say(w, c,
            Str8F(arena, "%.*s takes what is its own, and '%.*s' doesn't own it", Str8Expand(to), Str8Expand(name)));
        return;
    }
    u8 *is = &w->now.of[index_of(w, o)];
    if (*is == Own_Gone)
        say(w, c, Str8F(arena, "'%.*s' is given up a second time", Str8Expand(name)));
    else if (*is & Own_Gone)
        say(w, c, Str8F(arena, "'%.*s' may have been given up already", Str8Expand(name)));
    else if (*is & Own_Never)
        say(w, c, Str8F(arena, "'%.*s' may own nothing yet", Str8Expand(name)));
    *is = Own_Gone;
}

/* to a call, which ends it */
internal void give_to_call(Walk *w, CXCursor c, CXCursor decl, String8 to) {
    Owner *o = owner_of(w, decl);
    if (o)
        look_at_order(w, c, o);
    give(w, c, decl, to);
    if (o)
        end_scope(w, o);
}

/* c, which may be owned, goes into the variable */
internal b32 put(Walk *w, CXCursor c, CXCursor decl) {
    CXCursor from = variable_in(c);
    Owner *source = clang_Cursor_isNull(from) ? 0 : owner_of(w, from);
    b32 is_made = makes_owned(w, c);
    if (!is_made && !source)
        return b_false;
    if (is_made)
        expression(w, strip(c));
    else
        give(w, c, from, Str8Lit("the variable"));
    Owner *o = new_owner(w, decl);
    if (!o)
        return b_true;
    u8 *is = &w->now.of[index_of(w, o)];
    if (*is & Own_Held)
        say(w, c,
            Str8F(w->l->arena, "'%.*s' is written over while it %s something", Str8Expand(o->name),
                  *is == Own_Held ? "owns" : "may own"));
    *is = Own_Held;
    return b_true;
}

/* the way ends here for all that is declared deeper than `depth` */
internal void leave(Walk *w, CXSourceLocation at, u32 depth, char const *how) {
    for (u32 i = 0; i < w->owner_count; i++) {
        Owner *o = &w->owners[i];
        u8 *is = &w->now.of[i];
        if (o->depth <= depth)
            continue;
        if (*is & Own_Held) {
            Place from = place_of(w->l, clang_getCursorLocation(o->decl));
            say_at(w, at,
                   Str8F(w->l->arena, "%s '%.*s' (line %u) %s given up", how, Str8Expand(o->name), from.line,
                         *is == Own_Held ? "is not" : "may not be"));
        }
        *is = Own_Never;
    }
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

internal void call(Walk *w, CXCursor c) {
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
        if (!is_own || clang_Cursor_isNull(variable_in(arg)))
            expression(w, is_own && makes_owned(w, arg) ? strip(arg) : arg);
        look_at_arenas(w, arg);
    }
    param = sig ? sig->sig.type->params : 0;
    for (int i = 0; i < count && param; i++, param = param->next)
        if (param->lock)
            use_lock(w, clang_Cursor_getArgument(c, (unsigned)i), param->lock, sig->sig.name);
    param = sig ? sig->sig.type->params : 0;
    for (int i = 0; i < count && param; i++, param = param->next) {
        if (!param->own)
            continue;
        CXCursor arg = clang_Cursor_getArgument(c, (unsigned)i);
        CXCursor decl = variable_in(arg);
        String8 to = Str8F(arena, "'%.*s'", Str8Expand(sig->sig.name));
        if (!clang_Cursor_isNull(decl))
            give_to_call(w, arg, decl, to);
        else if (!makes_owned(w, arg))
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
    if (makes_owned(w, c))
        dropped(w, strip(c));
    expression(w, c);
}

internal void either_way(Walk *w, CXCursor c) {
    State before = w->now;
    part(w, c);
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

internal void expression(Walk *w, CXCursor c) {
    enum CXCursorKind k = clang_getCursorKind(c);
    CXCursor variable = k == CXCursor_MemberRefExpr ? value_in_variable(w, c) : clang_getNullCursor();
    if (k == CXCursor_MemberRefExpr)
        look_at_guard(w, c);
    if (!clang_Cursor_isNull(variable)) {
        Owner *o = owner_of(w, clang_getCursorReferenced(variable));
        if (o)
            use(w, variable, o);
        return;
    }
    if (k == CXCursor_CallExpr) {
        call(w, c);
        return;
    }
    if (k == CXCursor_DeclRefExpr) {
        Owner *o = owner_of(w, clang_getCursorReferenced(c));
        if (o)
            use(w, c, o);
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
        CXCursor to = variable_in(parts.v[0]);
        if (!clang_Cursor_isNull(to) && put(w, parts.v[1], to))
            return;
        CXCursor from = variable_in(parts.v[1]);
        Owner *o = clang_Cursor_isNull(from) ? 0 : owner_of(w, from);
        if (o)
            say(w, parts.v[1], Str8F(w->l->arena, "'%.*s' is kept where cbelt can't follow it", Str8Expand(o->name)));
        part(w, parts.v[1]);
        if (clang_Cursor_isNull(to))
            expression(w, parts.v[0]);
        else
            revive(w, to);
        return;
    }
    if (parts.count == 2 && (op == CXBinaryOperator_LAnd || op == CXBinaryOperator_LOr)) {
        part(w, parts.v[0]);
        either_way(w, parts.v[1]);
        return;
    }
    if (parts.count == 3 && k == CXCursor_ConditionalOperator) {
        part(w, parts.v[0]);
        State before = w->now;
        part(w, parts.v[1]);
        State yes = w->now;
        w->now = before;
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
        if (clang_Cursor_isNull(value))
            revive(w, decl); /* nothing is in it yet */
        if (clang_Cursor_isNull(value))
            continue;
        if (!is_local(decl) || !put(w, value, decl))
            part(w, value);
        revive(w, decl);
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
        part(w, parts->condition);
    if (!parts->step_first && !is_always(parts->condition))
        merge(out, &w->now);
    statement(w, parts->body);
    merge(&w->now, &w->loop->at_continue);
    if (!clang_Cursor_isNull(parts->step))
        part(w, parts->step);
    if (parts->step_first) {
        part(w, parts->condition);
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

internal void return_statement(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    b32 gives = w->sig && !w->sig->sig.error.size && w->sig->sig.type->inner->own;
    if (parts.count) {
        CXCursor value = parts.v[0];
        CXCursor from = variable_in(value);
        if (gives && !clang_Cursor_isNull(from))
            give(w, value, from, Str8Lit("the result"));
        else if (gives && makes_owned(w, value))
            expression(w, strip(value));
        else
            part(w, value);
        b32 is_seen = !clang_Cursor_isNull(from) || makes_owned(w, value);
        if (gives && !is_seen)
            say(w, value, Str8Lit("the result is own, and it can't be seen who owns this"));
    }
    leave_locks(w, clang_getCursorLocation(c));
    leave(w, clang_getCursorLocation(c), 0, "returns, and");
    w->now.reached = b_false;
}

internal void if_statement(Walk *w, CXCursor c) {
    CursorList parts = parts_of(w, c);
    if (parts.count < 2)
        return;
    part(w, parts.v[0]);
    State before = w->now;
    w->depth++; /* a branch without braces is a block, too */
    statement(w, parts.v[1]);
    State yes = w->now;
    w->now = before;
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
    w->now.reached = b_true;
    MemSet(w->now.of, Own_Never, sizeof(w->now.of));
    MemSet(w->now.view, View_Good, sizeof(w->now.view));
    MemSet(w->now.lock, Own_AsBefore, sizeof(w->now.lock));
    take_views(w, t.arena);
    w->depth = 1;
    SigType *param = w->sig && !w->sig->sig.error.size ? w->sig->sig.type->params : 0;
    for (int i = 0; param && i < clang_Cursor_getNumArguments(fn); i++, param = param->next) {
        Owner *o = param->own ? new_owner(w, clang_Cursor_getArgument(fn, (unsigned)i)) : 0;
        if (o)
            w->now.of[index_of(w, o)] = Own_Held;
    }
    CursorList parts = parts_of(w, fn);
    if (parts.count) {
        statement(w, parts.v[parts.count - 1]);
        leave_locks(w, brace_of(w, parts.v[parts.count - 1]));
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
