#include "sig.h"
#include <cbelt.h>
#include "names.h"

#define SIG_MAX_DEPTH 64

typedef enum {
    Tok_End,
    Tok_Ident,
    Tok_Var,
    Tok_Arrow,
    Tok_Open,
    Tok_Close,
    Tok_Colon,
    Tok_Dots,
    Tok_Dot,
    Tok_Equals,
    Tok_Bar,
    Tok_Plus,
    Tok_Minus,
    Tok_Comma,
    Tok_Question,
    Tok_NotEqual,
    Tok_Bad
} TokKind;

typedef struct {
    Arena *arena;
    String8 rest; /* after the token */
    TokKind kind;
    String8 tok;
    String8 error;
    u32 depth;
} Parser;

internal b32 is_ident(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

internal usize ident_length(String8 s, usize from) {
    usize n = from;
    while (n < s.size && is_ident(s.str[n]))
        n++;
    return n;
}

internal TokKind one_byte(u8 c) {
    switch (c) {
    case '(':
        return Tok_Open;
    case ')':
        return Tok_Close;
    case ':':
        return Tok_Colon;
    case '.':
        return Tok_Dot;
    case '=':
        return Tok_Equals;
    case '|':
        return Tok_Bar;
    case '+':
        return Tok_Plus;
    case '-':
        return Tok_Minus;
    case ',':
        return Tok_Comma;
    case '?':
        return Tok_Question;
    default:
        return Tok_Bad;
    }
}

internal void advance(Parser *p) {
    String8 s = Str8Trim(p->rest);
    usize n = 1;
    if (!s.size) {
        p->kind = Tok_End;
        n = 0;
    } else if (is_ident(s.str[0])) {
        p->kind = Tok_Ident;
        n = ident_length(s, 0);
    } else if (s.str[0] == '\'') {
        n = ident_length(s, 1);
        p->kind = n > 1 ? Tok_Var : Tok_Bad;
    } else if (Str8HasPrefix(s, Str8Lit("->"))) {
        p->kind = Tok_Arrow;
        n = 2;
    } else if (Str8HasPrefix(s, Str8Lit("!="))) {
        p->kind = Tok_NotEqual;
        n = 2;
    } else if (Str8HasPrefix(s, Str8Lit("..."))) {
        p->kind = Tok_Dots;
        n = 3;
    } else {
        u8 c = s.str[0];
        p->kind = one_byte(c);
    }
    p->tok = Str8Prefix(s, n);
    p->rest = Str8Skip(s, n);
}

internal void fail(Parser *p, String8 wanted) {
    if (p->error.size)
        return;
    String8 got = p->kind == Tok_End ? Str8Lit("the end") : Str8F(p->arena, "'%.*s'", Str8Expand(p->tok));
    p->error = Str8F(p->arena, "expected %.*s, found %.*s", Str8Expand(wanted), Str8Expand(got));
}

internal b32 tok_is(Parser *p, String8 word) {
    return p->kind == Tok_Ident && Str8Match(p->tok, word);
}

internal SigType *make(Parser *p, SigTypeKind kind, String8 name, SigType *inner) {
    SigType *t = PushStruct(p->arena, SigType);
    t->kind = kind;
    t->name = name;
    t->inner = inner;
    return t;
}

internal SigType *parse_arrows(Parser *p);

/* a token of the kind, or an error; its text, and on to the next */
internal String8 take(Parser *p, TokKind kind, String8 wanted) {
    if (p->kind != kind)
        fail(p, wanted);
    String8 text = p->tok;
    advance(p);
    return text;
}

/* Hash ('k : object) */
internal SigType *parse_bounded(Parser *p, SigType *of) {
    advance(p);
    SigType *t = make(p, SigType_Arg, take(p, Tok_Var, Str8Lit("a parameter, as 'k")), of);
    take(p, Tok_Colon, Str8Lit("':' and its kind"));
    t->bound = take(p, Tok_Ident, Str8Lit("a kind"));
    take(p, Tok_Close, Str8Lit("')'"));
    return t;
}

internal SigType *parse_type(Parser *p);

/* locks u32 ptr */
internal SigType *parse_lock(Parser *p, SigLock lock) {
    advance(p);
    SigType *t = parse_type(p);
    t->lock = lock;
    return t;
}

/* own ArenaTemp 'r */
internal SigType *parse_own(Parser *p) {
    advance(p);
    SigType *t = parse_type(p);
    t->own = b_true;
    return t;
}

/* clears Arena 'r ptr */
internal SigType *parse_clears(Parser *p) {
    advance(p);
    SigType *t = parse_type(p);
    t->clears = b_true;
    return t;
}

internal SigType *parse_type(Parser *p) {
    if (tok_is(p, Str8Lit("own")))
        return parse_own(p);
    if (tok_is(p, Str8Lit("clears")))
        return parse_clears(p);
    if (tok_is(p, Str8Lit("locks")))
        return parse_lock(p, SigLock_Locks);
    if (tok_is(p, Str8Lit("unlocks")))
        return parse_lock(p, SigLock_Unlocks);
    if (tok_is(p, Str8Lit("locked")))
        return parse_lock(p, SigLock_Locked);
    SigType *t = make(p, SigType_Name, p->tok, 0);
    if (p->kind == Tok_Open) {
        advance(p);
        t = parse_arrows(p);
        if (p->kind != Tok_Close)
            fail(p, Str8Lit("')'"));
    } else if (p->kind == Tok_Var) {
        t->kind = SigType_Var;
    } else if (tok_is(p, Str8Lit("struct")) || tok_is(p, Str8Lit("enum"))) {
        String8 word = p->tok;
        advance(p);
        if (p->kind != Tok_Ident)
            fail(p, Str8Lit("a name"));
        t->name = Str8Cat3(p->arena, word, Str8Lit(" "), p->tok);
    } else if (p->kind != Tok_Ident) {
        fail(p, Str8Lit("a type"));
    }
    if (p->error.size)
        return t;
    advance(p);
    while ((p->kind == Tok_Ident || p->kind == Tok_Var || p->kind == Tok_Open) && !tok_is(p, Str8Lit("where")) &&
           !tok_is(p, Str8Lit("under")) && !tok_is(p, Str8Lit("by"))) {
        if (p->kind == Tok_Open) {
            t = parse_bounded(p, t);
            continue;
        }
        SigTypeKind kind = tok_is(p, Str8Lit("ptr"))      ? SigType_Ptr
                           : tok_is(p, Str8Lit("const"))  ? SigType_Const
                           : tok_is(p, Str8Lit("option")) ? SigType_Option
                                                          : SigType_Arg;
        t = make(p, kind, p->tok, t);
        advance(p);
    }
    return t;
}

internal SigType *parse_arrows(Parser *p) {
    if (++p->depth > SIG_MAX_DEPTH)
        fail(p, Str8Lit("fewer parentheses"));
    SigType *fn = make(p, SigType_Fn, Str8Lit(""), 0);
    SigType *last = 0;
    u32 count = 0;
    while (!p->error.size) {
        if (p->kind == Tok_Dots) {
            fn->variadic = b_true;
            advance(p);
            if (p->kind != Tok_Arrow)
                fail(p, Str8Lit("'->' after '...'"));
            advance(p);
            fn->inner = parse_type(p);
            if (p->kind == Tok_Arrow)
                fail(p, Str8Lit("only the result after '...'"));
            break;
        }
        SigType *t = parse_type(p);
        if (p->kind != Tok_Arrow) {
            fn->inner = t;
            break;
        }
        advance(p);
        count++;
        if (last)
            last->next = t;
        else
            fn->params = t;
        last = t;
    }
    p->depth--;
    if (!count && !fn->variadic)
        return fn->inner ? fn->inner : fn;
    /* unit -> t takes nothing */
    if (count == 1 && !fn->variadic && fn->params && fn->params->kind == SigType_Name &&
        Str8Match(fn->params->name, Str8Lit("unit")))
        fn->params = 0;
    return fn;
}

internal SigParam *add_param(Parser *p, SigParam *last, String8 name, String8 of) {
    SigParam *param = PushStruct(p->arena, SigParam);
    param->name = name;
    param->of = of;
    if (last)
        last->next = param;
    return param;
}

/* ('k : object) ('r : region) */
internal SigParam *parse_params(Parser *p) {
    SigParam *first = 0;
    SigParam *last = 0;
    while (p->kind == Tok_Open && !p->error.size) {
        advance(p);
        b32 makes = p->kind == Tok_Plus;
        b32 hidden = p->kind == Tok_Question;
        if (makes || hidden)
            advance(p);
        String8 name = take(p, Tok_Var, Str8Lit("a parameter, as 'k"));
        take(p, Tok_Colon, Str8Lit("':' and its kind"));
        String8 of = take(p, Tok_Ident, Str8Lit("a kind"));
        take(p, Tok_Close, Str8Lit("')'"));
        last = add_param(p, last, name, of);
        last->makes = makes;
        last->hidden = hidden;
        if (!first)
            first = last;
    }
    return first;
}

/* = commit | tree */
internal SigParam *parse_brands(Parser *p) {
    take(p, Tok_Equals, Str8Lit("'='"));
    SigParam *first = add_param(p, 0, take(p, Tok_Ident, Str8Lit("a brand")), Str8Lit(""));
    SigParam *last = first;
    while (p->kind == Tok_Bar && !p->error.size) {
        advance(p);
        last = add_param(p, last, take(p, Tok_Ident, Str8Lit("a brand")), Str8Lit(""));
    }
    if (p->kind != Tok_End)
        fail(p, Str8Lit("'|' or the end"));
    return first;
}

internal SigWhere *parse_where(Parser *p) {
    SigWhere *first = 0;
    SigWhere *last = 0;
    do {
        advance(p); /* where, or a comma */
        SigWhere *clause = PushStruct(p->arena, SigWhere);
        clause->left = take(p, Tok_Var, Str8Lit("a region, as 'r"));
        b32 is_equal = p->kind == Tok_Equals;
        if (!is_equal && p->kind != Tok_NotEqual)
            fail(p, Str8Lit("'!=' or '='"));
        advance(p);
        clause->right = p->tok;
        clause->kind = p->kind == Tok_Var ? Where_Apart : is_equal ? Where_Scratch : Where_NotScratch;
        b32 is_scratch = tok_is(p, Str8Lit("scratch"));
        if (!is_scratch && (is_equal || p->kind != Tok_Var))
            fail(p, Str8Lit("scratch, or after '!=' a region"));
        advance(p);
        if (last)
            last->next = clause;
        else
            first = clause;
        last = clause;
    } while (p->kind == Tok_Comma && !p->error.size);
    return first;
}

/* none -1, none 0xffffffff */
internal void parse_none(Parser *p, Sig *sig) {
    advance(p);
    b32 is_minus = p->kind == Tok_Minus;
    if (is_minus)
        advance(p);
    String8 digits = take(p, Tok_Ident, Str8Lit("the number that means none, as -1"));
    b32 is_hex = Str8HasPrefix(digits, Str8Lit("0x"));
    String8 bare = is_hex ? Str8Skip(digits, 2) : digits;
    b32 is_number = bare.size != 0;
    for (usize i = 0; i < bare.size; i++) {
        u8 c = bare.str[i];
        is_number &= (c >= '0' && c <= '9') || (is_hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
    }
    if (!is_number && !p->error.size)
        p->error = Str8F(p->arena, "expected the number that means none, as -1, found '%.*s'", Str8Expand(digits));
    u64 is = Str8ToU64(bare, is_hex ? 16 : 10);
    sig->none = is_minus ? Str8Cat2(p->arena, Str8Lit("-"), digits) : digits;
    sig->none_is = is_minus ? 0 - is : is;
}

internal void parse_type_decl(Parser *p, Sig *sig, b32 is_newtype) {
    sig->params = parse_params(p);
    if (is_newtype) {
        take(p, Tok_Equals, Str8Lit("'=' and the C type"));
        sig->type = make(p, SigType_Name, take(p, Tok_Ident, Str8Lit("the C type")), 0);
        for (SigType *last = sig->type; p->kind == Tok_Bar; last = last->next) {
            advance(p);
            last->next = make(p, SigType_Name, take(p, Tok_Ident, Str8Lit("another C type")), 0);
        }
        if (tok_is(p, Str8Lit("none")))
            parse_none(p, sig);
    }
    if (!is_newtype && tok_is(p, Str8Lit("where")))
        sig->where = parse_where(p);
    if (p->kind != Tok_End)
        fail(p, Str8Lit("('k : KIND), 'where' or the end"));
}

/* 's != 'c, 's = scratch */

/* : TYPE where ... */
internal void parse_typing(Parser *p, Sig *sig) {
    take(p, Tok_Colon, Str8Lit("':'"));
    if (p->error.size)
        return;
    sig->type = parse_arrows(p);
    if (!p->error.size && sig->kind == Sig_Val && sig->type->kind != SigType_Fn)
        sig->kind = Sig_Const;
    if (sig->unsafe && sig->kind == Sig_Const)
        fail(p, Str8Lit("'->' (a function's type)"));
    if (sig->kind == Sig_Field && !p->error.size && tok_is(p, Str8Lit("by"))) {
        advance(p);
        sig->by = parse_type(p);
    }
    if (sig->kind == Sig_Field && tok_is(p, Str8Lit("under"))) {
        advance(p);
        sig->under = take(p, Tok_Ident, Str8Lit("a lock beside the field"));
    }
    if (tok_is(p, Str8Lit("where")))
        sig->where = parse_where(p);
    if (p->kind != Tok_End)
        fail(p, Str8Lit("'->', 'where' or the end"));
}

Sig Sig_Parse(Arena *arena, String8 text) {
    Sig sig = { 0 };
    Parser parser = { .arena = arena, .rest = text };
    Parser *p = &parser;
    advance(p);
    if (tok_is(p, Str8Lit("heap")) && Str8HasPrefix(Str8Trim(p->rest), Str8Lit("type "))) {
        sig.on_heap = b_true;
        advance(p);
    }
    /* a function may be called type, newtype, kind or unsafe: then a ':' follows */
    String8 after = Str8Trim(p->rest);
    b32 is_name = Str8HasPrefix(after, Str8Lit(":")) || Str8HasPrefix(after, Str8Lit("."));
    if (!is_name && tok_is(p, Str8Lit("type")))
        sig.kind = Sig_Type;
    else if (!is_name && tok_is(p, Str8Lit("kind")))
        sig.kind = Sig_Kind;
    else if (!is_name && tok_is(p, Str8Lit("unsafe")))
        sig.unsafe = b_true;
    b32 is_newtype = !is_name && tok_is(p, Str8Lit("newtype"));
    if (is_newtype)
        sig.kind = Sig_Type;
    if (sig.kind != Sig_Val || sig.unsafe)
        advance(p);
    sig.name = take(p, Tok_Ident, Str8Lit("a name"));
    if (sig.kind == Sig_Val && !sig.unsafe && p->kind == Tok_Dot) {
        advance(p);
        sig.kind = Sig_Field;
        sig.owner = sig.name;
        sig.name = take(p, Tok_Ident, Str8Lit("a field's name"));
    }
    if (sig.kind == Sig_Type)
        parse_type_decl(p, &sig, is_newtype);
    else if (sig.kind == Sig_Kind)
        sig.params = parse_brands(p);
    else
        parse_typing(p, &sig);
    sig.error = p->error;
    return sig;
}
