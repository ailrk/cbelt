/* solve.h: first all numbers, since they say what brands meet; then brands; then regions. */
#include "solve.h"
#include "kind.h"
#include <cbelt.h>
#include "names.h"

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

/* intrusive singly linked queue: first/last pointers, node->next */
#define SLLQueuePush(f, l, n)                                                                                          \
    ((f) == 0 ? ((f) = (l) = (n), (n)->next = 0) : ((l)->next = (n), (l) = (n), (n)->next = 0))

struct BrandRule {
    BrandRule *next;
    Brand *from, *to;
    Relation relation;
    Flow *flow;
};

struct RegionRule {
    RegionRule *next;
    Region *from, *to;
    Relation relation;
    Flow *flow;
};

struct ScratchRule {
    ScratchRule *next;
    Region *region;
    CXCursor at;
    String8 what;
};

struct NumberRule {
    NumberRule *next;
    Number *from, *to;
    Relation relation;
    Flow *flow;
    b32 behind; /* a pointer: not the value itself */
    b32 linked; /* its brands are said */
};

struct NumberOp {
    NumberOp *next;
    NumberOpKind op;
    Number *a, *b, *result;
    Flow *flow;
};

/* ---- making ---- */

Brand *Solve_NewBrand(Solver *s, BrandKind kind, String8 name) {
    Brand *b = PushStruct(s->l->arena, Brand);
    b->kind = kind;
    b->name = name;
    return b;
}

Ty *Solve_NewNamed(Solver *s, String8 name) {
    Ty *t = PushStruct(s->l->arena, Ty);
    t->kind = Ty_Named;
    t->name = name;
    SigNode *type = Kind_FindType(s->l, name);
    BrandList **last = &t->brands;
    for (SigParam *p = type ? type->sig.params : 0; p; p = p->next) {
        if (p->hidden)
            continue;
        BrandList *b = PushStruct(s->l->arena, BrandList);
        if (Kind_IsRegion(p))
            b->region = Region_New(s->l->arena);
        else
            b->brand = Solve_NewBrand(s, Brand_Open, p->name);
        b->makes = p->makes;
        *last = b;
        last = &b->next;
    }
    return t;
}

Ty *Solve_NewNumber(Solver *s, NumberState state, Ty *is) {
    Ty *t = PushStruct(s->l->arena, Ty);
    t->kind = Ty_Number;
    t->number = PushStruct(s->l->arena, Number);
    t->number->state = state;
    t->number->is = is;
    return t;
}

Ty *Solve_OpenNumber(Solver *s) {
    Ty *t = Solve_NewNumber(s, Number_Unknown, 0);
    t->number->open = b_true;
    return t;
}

Ty *Solve_Known(Ty *t) {
    while (t->kind == Ty_Open && t->inner)
        t = t->inner;
    return t;
}

/* ---- what is said ---- */

internal Flow *new_flow(Solver *s, Ty *from, Ty *to, CXCursor at, String8 what) {
    Flow *f = PushStruct(s->l->arena, Flow);
    f->from = from;
    f->to = to;
    f->at = at;
    f->what = what;
    SLLQueuePush(s->flows, s->last_flow, f);
    return f;
}

internal void add_region(Solver *s, Region *from, Region *to, Relation relation, Flow *flow) {
    if (relation == Relation_Compared || !from || !to)
        return;
    RegionRule *r = PushStruct(s->l->arena, RegionRule);
    r->from = from;
    r->to = to;
    r->relation = relation;
    r->flow = flow;
    SLLQueuePush(s->region_rules, s->last_region_rule, r);
}

internal void add_brands(Solver *s, Ty *from, Ty *to, Relation relation, Flow *flow) {
    BrandList *b = to->brands;
    for (BrandList *a = from->brands; a && b; a = a->next, b = b->next) {
        if (a->region && b->region)
            add_region(s, a->region, b->region, a->makes ? Relation_Goes : relation, flow);
        if (!a->brand || !b->brand)
            continue;
        BrandRule *r = PushStruct(s->l->arena, BrandRule);
        r->from = a->brand;
        r->to = b->brand;
        r->relation = relation;
        r->flow = flow;
        SLLQueuePush(s->brand_rules, s->last_brand_rule, r);
    }
}

internal void add_types(Solver *s, Ty *from, Ty *to, Relation relation, Flow *flow, b32 in_pointer) {
    from = Solve_Known(from);
    to = Solve_Known(to);
    if (from == to || from->kind == Ty_Plain || to->kind == Ty_Plain)
        return;
    if (to->kind == Ty_Open) {
        to->inner = from;
        return;
    }
    if (from->kind == Ty_Open) {
        from->inner = to;
        return;
    }
    if (from->kind == Ty_Abstract || to->kind == Ty_Abstract)
        return;
    if (from->kind != to->kind) {
        flow->other_type |= in_pointer; /* else C has said it, or it is a 0 */
        return;
    }
    if (from->kind == Ty_Ptr) {
        add_region(s, from->region, to->region, relation, flow);
        /* what can be written to from the other side must be the very same; who only
         * asks whether two pointers are equal writes nothing */
        Relation inside = to->read_only ? Relation_Goes : Relation_Same;
        add_types(s, from->inner, to->inner, relation == Relation_Compared ? relation : inside, flow, b_true);
    } else if (from->kind == Ty_Function) {
        /* it will be given what `to` is given, and gives what `to` is to give */
        Ty *a = from->params;
        for (Ty *b = to->params; a && b; a = a->next, b = b->next)
            add_types(s, b, a, Relation_Goes, flow, b_false);
        add_types(s, from->result, to->result, Relation_Goes, flow, b_false);
    } else if (from->kind == Ty_Number) {
        NumberRule *r = PushStruct(s->l->arena, NumberRule);
        r->from = from->number;
        r->to = to->number;
        r->relation = relation;
        r->flow = flow;
        r->behind = in_pointer;
        SLLQueuePush(s->number_rules, s->last_number_rule, r);
    } else if (!Str8Match(from->name, to->name)) {
        flow->other_type |= in_pointer;
    } else if (relation != Relation_Compared) {
        add_brands(s, from, to, relation, flow);
    }
}

void Solve_Say(Solver *s, Ty *from, Ty *to, Relation relation, CXCursor at, String8 what) {
    add_types(s, from, to, relation, new_flow(s, from, to, at, what), b_false);
}

void Solve_Move(Solver *s, Ty *from, Ty *to, CXCursor at, String8 what) {
    Flow *flow = new_flow(s, from, to, at, what);
    flow->moves = b_true;
    add_types(s, from, to, Relation_Goes, flow, b_false);
}

Ty *Solve_Operator(Solver *s, NumberOpKind op, Ty *a, Ty *b, CXCursor at) {
    Ty *result = Solve_OpenNumber(s);
    NumberOp *o = PushStruct(s->l->arena, NumberOp);
    o->op = op;
    o->a = a->number;
    o->b = b->number;
    o->result = result->number;
    o->flow = new_flow(s, a, b, at, Str8Lit(""));
    o->next = s->number_ops;
    s->number_ops = o;
    return result;
}

/* ---- numbers ---- */

internal Number *number_of(Number *n) {
    while (n->same)
        n = n->same;
    return n;
}

Number *Solve_Number(Ty *t) {
    return number_of(t->number);
}

internal b32 same_newtype(Number *a, Number *b) {
    return a->state == Number_New && b->state == Number_New && Str8Match(a->is->name, b->is->name);
}

/* true if n is now less known than it was */
internal b32 raise_number(Solver *s, Number *n, Number *by) {
    if (!n->open || by->state == Number_Unknown || n->state == Number_Plain || same_newtype(n, by))
        return b_false;
    if (n->state == Number_Unknown && by->state == Number_New) {
        n->is = Solve_NewNamed(s, by->is->name); /* its brands follow from all that goes in */
        n->state = Number_New;
        return b_true;
    }
    n->state = Number_Plain;
    return b_true;
}

internal b32 step_op(Solver *s, NumberOp *o, b32 last) {
    Number *a = number_of(o->a);
    Number *b = number_of(o->b);
    Number *result = number_of(o->result);
    b32 is_new = a->state == Number_New || b->state == Number_New;
    b32 unknown = a->state == Number_Unknown || b->state == Number_Unknown;
    if (a->state == Number_Unknown && b->state == Number_Unknown)
        return b_false;
    /* i + 1, where i may yet turn out to have a meaning: wait */
    if (unknown && !is_new && !last)
        return b_false;
    b32 keeps = (o->op == NumberOp_Add && a->state != b->state) ||
                (o->op == NumberOp_Sub && a->state == Number_New && b->state != Number_New);
    Number plain = { .state = Number_Plain };
    Number *by = keeps && is_new ? (a->state == Number_New ? a : b) : &plain;
    b32 changed = raise_number(s, result, by);
    if (changed && result->state == Number_New)
        add_brands(s, by->is, result->is, Relation_Same, o->flow);
    return changed;
}

internal b32 step_numbers(Solver *s, b32 last) {
    b32 changed = b_false;
    for (NumberRule *r = s->number_rules; r; r = r->next) {
        Number *from = number_of(r->from);
        Number *to = number_of(r->to);
        if (r->relation == Relation_Goes)
            changed |= raise_number(s, to, from);
        if (r->relation == Relation_Goes && r->behind && from->maybe && to->open && !to->maybe)
            changed = to->maybe = b_true;
    }
    for (NumberOp *o = s->number_ops; o; o = o->next)
        changed |= step_op(s, o, last);
    return changed;
}

/* nothing goes in but constants: it is what it is used as */
internal b32 numbers_from_use(Solver *s) {
    for (NumberRule *r = s->number_rules; r; r = r->next) {
        Number *from = number_of(r->from);
        Number *to = number_of(r->to);
        if (r->relation == Relation_Same)
            continue;
        if (from->state == Number_Unknown && to->state == Number_New && raise_number(s, from, to))
            return b_true;
        b32 both_ways = r->relation == Relation_Compared;
        if (both_ways && to->state == Number_Unknown && from->state == Number_New && raise_number(s, to, from))
            return b_true;
    }
    return b_false;
}

internal void join_numbers(Solver *s) {
    for (NumberRule *r = s->number_rules; r; r = r->next) {
        Number *from = number_of(r->from);
        Number *to = number_of(r->to);
        if (r->relation != Relation_Same || from == to)
            continue;
        if (from->open && to->open)
            to->maybe |= from->maybe;
        if (from->open)
            from->same = to;
        else if (to->open)
            to->same = from;
        else if (from->state != to->state || from->maybe != to->maybe ||
                 (from->state == Number_New && !same_newtype(from, to)))
            r->flow->failed = b_true;
        else if (from->state == Number_New)
            add_brands(s, from->is, to->is, Relation_Same, r->flow);
    }
}

internal void check_numbers(Solver *s) {
    for (NumberRule *r = s->number_rules; r; r = r->next) {
        Number *from = number_of(r->from);
        Number *to = number_of(r->to);
        if (r->relation == Relation_Same || from == to)
            continue;
        /* a value is tested where it is used (own.c); all that a pointer leads to can't be */
        if (r->relation == Relation_Goes && r->behind && from->maybe && !to->maybe && to->state == Number_New)
            r->flow->failed = b_true;
        if (same_newtype(from, to))
            add_brands(s, from->is, to->is, r->relation, r->flow);
        else if (r->relation == Relation_Goes)
            r->flow->failed |= to->state == Number_New && from->state != Number_Unknown;
        else
            r->flow->failed |= to->state == Number_New && from->state == Number_New;
    }
    for (NumberOp *o = s->number_ops; o; o = o->next) {
        Number *a = number_of(o->a);
        Number *b = number_of(o->b);
        if (a->state != Number_New || b->state != Number_New || o->op == NumberOp_Other)
            continue;
        if (o->op == NumberOp_Sub && same_newtype(a, b)) {
            add_brands(s, a->is, b->is, Relation_Compared, o->flow);
            o->flow->wrong = Str8Lit("subtracts");
            continue;
        }
        o->flow->failed = b_true;
        o->flow->wrong = o->op == NumberOp_Add ? Str8Lit("adds") : Str8Lit("subtracts");
    }
}

/* ---- brands ---- */

internal Brand *brand_of(Brand *b) {
    while (b->same)
        b = b->same;
    return b;
}

/* a named or fixed one; 0: not known */
internal Brand *known_brand(Brand *b) {
    b = brand_of(b);
    return b->kind == Brand_Open ? b->low : b;
}

internal b32 is_any(Brand *b) {
    return b->kind == Brand_Named && Str8Match(b->name, Str8Lit("any"));
}

internal b32 same_brand(Brand *a, Brand *b) {
    return a->kind == b->kind && Str8Match(a->name, b->name);
}

/* may a be used as b? */
internal b32 is_under(Solver *s, Brand *a, Brand *b) {
    if (same_brand(a, b) || is_any(b))
        return b_true;
    if (b->kind != Brand_Named || is_any(a))
        return b_false;
    String8 name = a->kind == Brand_Fixed ? a->bound : a->name;
    if (a->kind == Brand_Fixed && Str8Match(name, b->name))
        return b_true;
    return name.size && Kind_Holds(s->l, b->name, name);
}

/* the smallest that both can be used as */
internal Brand *join_of(Solver *s, Brand *a, Brand *b) {
    if (is_under(s, a, b))
        return b;
    if (is_under(s, b, a))
        return a;
    String8 name_a = a->kind == Brand_Fixed ? a->bound : a->name;
    String8 name_b = b->kind == Brand_Fixed ? b->bound : b->name;
    String8 group = name_a.size && name_b.size ? Kind_GroupOf(s->l, name_a, name_b) : (String8){ 0 };
    return Solve_NewBrand(s, Brand_Named, group.size ? group : Str8Lit("any"));
}

internal b32 raise_brand(Solver *s, Brand *b, Brand *by) {
    if (b->kind != Brand_Open || !by)
        return b_false;
    if (b->strict && b->low && !is_under(s, b->low, by))
        return b_false;
    Brand *low = b->low ? join_of(s, b->low, by) : by;
    if (b->low && same_brand(low, b->low))
        return b_false;
    b->low = low;
    return b_true;
}

internal void join_brands(BrandRule *rules) {
    for (BrandRule *r = rules; r; r = r->next) {
        Brand *from = brand_of(r->from);
        Brand *to = brand_of(r->to);
        if (r->relation != Relation_Same || from == to)
            continue;
        b32 strict = from->strict && to->strict;
        if (from->kind == Brand_Open)
            from->same = to;
        else if (to->kind == Brand_Open)
            to->same = from;
        else
            r->flow->failed |= !same_brand(from, to);
        brand_of(from)->strict = strict; /* a local's array is as wide as the local */
    }
}

internal b32 brands_from_use(Solver *s) {
    for (BrandRule *r = s->brand_rules; r; r = r->next) {
        Brand *from = brand_of(r->from);
        if (r->relation == Relation_Goes && from->kind == Brand_Open && !from->low &&
            raise_brand(s, from, known_brand(r->to)))
            return b_true;
    }
    return b_false;
}

internal void solve_brands(Solver *s) {
    join_brands(s->brand_rules);
    b32 changed = b_true;
    while (changed) {
        changed = b_false;
        for (BrandRule *r = s->brand_rules; r; r = r->next)
            if (r->relation == Relation_Goes)
                changed |= raise_brand(s, brand_of(r->to), known_brand(r->from));
        if (!changed)
            changed = brands_from_use(s);
    }
    for (BrandRule *r = s->brand_rules; r; r = r->next) {
        Brand *from = known_brand(r->from);
        Brand *to = known_brand(r->to);
        if (!from || !to || r->relation == Relation_Same)
            continue;
        b32 fits = is_under(s, from, to) || (r->relation == Relation_Compared && is_under(s, to, from));
        r->flow->failed |= !fits;
    }
}

/* ---- regions ---- */

internal b32 join_regions(Solver *s, RegionRule *r) {
    Region *from = Region_Known(r->from);
    Region *to = Region_Known(r->to);
    if (from == to)
        return b_false;
    if (from->is && to->is) {
        if (r->flow->moves && from->is->kind == Origin_Scope) {
            Region_Keep(s->l->arena, from->is, to->is);
        } else if (r->flow->moves && to->is->kind == Origin_Scope && Region_Outlives(from->is, to->is)) {
            Region_Add(s->l->arena, &to->is->holds, from->is); /* n->next = l->head: a new node before older ones */
        } else if (from->is != to->is && !r->flow->lives) {
            r->flow->lives = from->is;
            r->flow->wanted = to->is;
        }
        return b_false;
    }
    Region *open = from->is ? to : from;
    Region *kept = from->is ? from : to;
    /* what went into the one is now in the other: told below, if it may not be */
    Region *before = Region_New(s->l->arena);
    before->set = open->set;
    open->same = kept;
    if (before->set)
        add_region(s, before, kept, Relation_Goes, r->flow);
    return b_true;
}

internal b32 raise_region(Solver *s, RegionRule *r) {
    Region *to = Region_Known(r->to);
    b32 changed = b_false;
    for (OriginSet *o = Region_Origins(s->l->arena, r->from); o; o = o->next) {
        if (!to->is)
            changed |= Region_Add(s->l->arena, &to->set, o->origin);
        else if (o->origin != to->is && o->origin->kind != Origin_Static && Region_Outlives(o->origin, to->is) &&
                 !Region_Has(o->origin->within, to->is)) /* what it owns ends when it says so */
            changed |= Region_Add(s->l->arena, &to->is->holds, o->origin);
    }
    return changed;
}

internal void solve_regions(Solver *s) {
    for (RegionRule *r = s->region_rules; r; r = r->next)
        if (r->relation == Relation_Same)
            join_regions(s, r);
    b32 changed = b_true;
    while (changed) {
        changed = b_false;
        for (RegionRule *r = s->region_rules; r; r = r->next)
            if (r->relation == Relation_Goes)
                changed |= raise_region(s, r);
    }
    /* what is given away lives with who has it now */
    for (RegionRule *r = s->region_rules; r; r = r->next)
        for (OriginSet *o = r->flow->moves ? Region_Origins(s->l->arena, r->from) : 0; o; o = o->next)
            for (OriginSet *by = Region_Origins(s->l->arena, r->to); by && o->origin->kind == Origin_Scope;
                 by = by->next)
                Region_Keep(s->l->arena, o->origin, by->origin);
    for (RegionRule *r = s->region_rules; r; r = r->next) {
        Region *to = Region_Known(r->to);
        if (r->relation != Relation_Goes || !to->is)
            continue;
        for (OriginSet *o = Region_Origins(s->l->arena, r->from); o; o = o->next) {
            if (Region_Outlives(o->origin, to->is) || r->flow->lives)
                continue;
            r->flow->lives = o->origin;
            r->flow->wanted = to->is;
        }
    }
}

void Solve_NoScratch(Solver *s, Region *region, CXCursor at, String8 what) {
    ScratchRule *r = PushStruct(s->l->arena, ScratchRule);
    r->region = region;
    r->at = at;
    r->what = what;
    r->next = s->scratch_rules;
    s->scratch_rules = r;
}

void Solve_OriginsIn(Solver *s, Ty *t, OriginSet **set) {
    t = Solve_Known(t);
    if (t->kind == Ty_Ptr) {
        for (OriginSet *o = t->region ? Region_Origins(s->l->arena, t->region) : 0; o; o = o->next)
            Region_Add(s->l->arena, set, o->origin);
        Solve_OriginsIn(s, t->inner, set);
    }
    for (BrandList *b = t->kind == Ty_Named ? t->brands : 0; b; b = b->next)
        for (OriginSet *o = b->region ? Region_Origins(s->l->arena, b->region) : 0; o; o = o->next)
            Region_Add(s->l->arena, set, o->origin);
}

/* ---- telling ---- */

internal String8 type_shown(Arena *arena, Ty *t) {
    t = Solve_Known(t);
    if (t->kind == Ty_Ptr)
        return Str8Cat2(arena, type_shown(arena, t->inner), t->read_only ? Str8Lit(" const ptr") : Str8Lit(" ptr"));
    if (t->kind == Ty_Number) {
        Number *n = number_of(t->number);
        String8 is = n->state == Number_New ? type_shown(arena, n->is) : Str8Lit("a plain number");
        return n->maybe ? Str8Cat2(arena, is, Str8Lit(" option")) : is;
    }
    if (t->kind == Ty_Abstract)
        return t->name;
    if (t->kind == Ty_Function) {
        String8List parts = { 0 };
        for (Ty *p = t->params; p; p = p->next)
            Str8ListPush(arena, &parts, type_shown(arena, p));
        Str8ListPush(arena, &parts, type_shown(arena, t->result));
        return Str8Cat3(arena, Str8Lit("("), Str8ListJoin(arena, &parts, Str8Lit(" -> ")), Str8Lit(")"));
    }
    String8 text = t->kind == Ty_Named ? t->name : Str8Lit("something");
    for (BrandList *b = t->brands; b; b = b->next) {
        if (!b->brand)
            continue;
        Brand *is = known_brand(b->brand);
        text = Str8Cat3(arena, text, Str8Lit(" "), is ? is->name : Str8Lit("_"));
    }
    return text;
}

internal void tell(Solver *s, Flow *f) {
    Arena *arena = s->l->arena;
    String8 have = Str8Cat3(arena, Str8Lit(MARK_HAVE), type_shown(arena, f->from), Str8Lit(MARK_END));
    String8 want = Str8Cat3(arena, Str8Lit(MARK_WANT), type_shown(arena, f->to), Str8Lit(MARK_END));
    String8 text =
        f->wrong.size ? Str8F(arena, "%.*s %.*s and %.*s", Str8Expand(f->wrong), Str8Expand(have), Str8Expand(want))
        : f->what.size
            ? Str8F(arena, "%.*s wants %.*s, and this is %.*s", Str8Expand(f->what), Str8Expand(want), Str8Expand(have))
            : Str8F(arena, "compares %.*s with %.*s", Str8Expand(have), Str8Expand(want));
    report(s->l, f->at, f->other_type ? "type" : "brand", text);
}

/* why what lives in the one can't go where the other is wanted */
internal void tell_region(Solver *s, Flow *f) {
    Arena *arena = s->l->arena;
    String8 lives = Region_Said(arena, f->lives);
    String8 wanted = Region_Said(arena, f->wanted);
    String8 what = f->what.size ? f->what : Str8Lit("this");
    char const *why = f->lives->kind == Origin_Param   ? ": nothing says it lives as long"
                      : f->lives->kind == Origin_Scope ? ", which is given up before"
                      : f->lives->kind == Origin_Stack ? ", which end with it"
                                                       : ": it can be written to, so it must be the very same";
    report(s->l, f->at, "region",
           Str8F(arena,
                 "%.*s wants what lives in " MARK_WANT "%.*s" MARK_END ", and this is in " MARK_HAVE "%.*s" MARK_END
                 "%s",
                 Str8Expand(what), Str8Expand(wanted), Str8Expand(lives), why));
}

internal void check_scratch(Solver *s) {
    for (ScratchRule *r = s->scratch_rules; r; r = r->next) {
        for (OriginSet *o = Region_Origins(s->l->arena, r->region); o; o = o->next) {
            Origin *is = o->origin;
            if (is->kind == Origin_Static || is->kind == Origin_Stack || is->no_scratch ||
                (is->kind == Origin_Scope && !is->scratch))
                continue;
            String8 said = Region_Said(s->l->arena, is);
            report(s->l, r->at, "region",
                   Str8F(s->l->arena, "%.*s must not be scratch, and " MARK_HAVE "%.*s" MARK_END " %s",
                         Str8Expand(r->what), Str8Expand(said), is->scratch ? "is" : "may be: say 'r != scratch"));
        }
    }
}

void Solve_All(Solver *s) {
    join_numbers(s);
    b32 changed = b_true;
    while (changed) {
        changed = step_numbers(s, b_false);
        if (!changed)
            changed = numbers_from_use(s);
        if (!changed)
            changed = step_numbers(s, b_true);
    }
    check_numbers(s);
    solve_brands(s);
    solve_regions(s);
    for (Flow *f = s->flows; f; f = f->next) {
        if (f->failed || f->other_type)
            tell(s, f);
        if (f->lives)
            tell_region(s, f);
    }
    check_scratch(s);
}
