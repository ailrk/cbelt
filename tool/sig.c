#include "sig.h"
#include <cbelt.h>
#include <cbelt_short.h>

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

//@ is_ident : u8 -> b32
internal b32 is_ident(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

//@ ident_length : String8 'a -> usize -> usize
internal usize ident_length(String8 s, usize from) {
    usize n = from;
    while (n < s.size && is_ident(s.str[n]))
        n++;
    return n;
}

//@ advance : Parser 'r ptr -> unit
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
    } else if (Str8HasPrefix(s, Str8Lit("..."))) {
        p->kind = Tok_Dots;
        n = 3;
    } else {
        u8 c = s.str[0];
        p->kind = c == '(' ? Tok_Open : c == ')' ? Tok_Close : c == ':' ? Tok_Colon : Tok_Bad;
    }
    p->tok = Str8Prefix(s, n);
    p->rest = Str8Skip(s, n);
}

//@ fail : Parser 'r ptr -> String8 'a -> unit
internal void fail(Parser *p, String8 wanted) {
    if (p->error.size)
        return;
    String8 got = p->kind == Tok_End ? Str8Lit("the end") : Str8F(p->arena, "'%.*s'", Str8Expand(p->tok));
    p->error = Str8F(p->arena, "expected %.*s, found %.*s", Str8Expand(wanted), Str8Expand(got));
}

//@ tok_is : Parser 'r ptr -> String8 'a -> b32
internal b32 tok_is(Parser *p, String8 word) {
    return p->kind == Tok_Ident && Str8Match(p->tok, word);
}

//@ make : Parser 'r ptr -> SigTypeKind -> String8 'r -> SigType 'r ptr option -> SigType 'r ptr
internal SigType *make(Parser *p, SigTypeKind kind, String8 name, SigType *inner) {
    SigType *t = PushStruct(p->arena, SigType);
    t->kind = kind;
    t->name = name;
    t->inner = inner;
    return t;
}

//@ parse_arrows : Parser 'r ptr -> SigType 'r ptr
internal SigType *parse_arrows(Parser *p);

//@ parse_type : Parser 'r ptr -> SigType 'r ptr
internal SigType *parse_type(Parser *p) {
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
    while ((p->kind == Tok_Ident || p->kind == Tok_Var) && !tok_is(p, Str8Lit("where"))) {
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
    if (count == 1 && !fn->variadic && fn->params->kind == SigType_Name && Str8Match(fn->params->name, Str8Lit("unit")))
        fn->params = 0;
    return fn;
}

Sig Sig_Parse(Arena *arena, String8 text) {
    Sig sig = { 0 };
    Parser parser = { .arena = arena, .rest = text };
    Parser *p = &parser;
    advance(p);
    /* a function may be called type: then a ':' follows */
    if (tok_is(p, Str8Lit("type")) && !Str8HasPrefix(Str8Trim(p->rest), Str8Lit(":"))) {
        sig.kind = Sig_Type;
        advance(p);
    }
    if (p->kind != Tok_Ident)
        fail(p, Str8Lit("a name"));
    sig.name = p->tok;
    if (sig.kind == Sig_Val && !p->error.size) {
        advance(p);
        if (p->kind != Tok_Colon)
            fail(p, Str8Lit("':'"));
        advance(p);
        sig.type = parse_arrows(p);
        if (!p->error.size && sig.type->kind != SigType_Fn)
            fail(p, Str8Lit("'->' (a function's type)"));
        if (tok_is(p, Str8Lit("where")))
            sig.where = Str8Trim(p->rest);
        else if (p->kind != Tok_End)
            fail(p, Str8Lit("'->', 'where' or the end"));
    }
    sig.error = p->error;
    return sig;
}
