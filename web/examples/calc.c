/* Reads arithmetic into a tree and evaluates it. */
#include <cbelt.h>
#include <cbelt_lib.h>
#include <stdio.h>

typedef struct Node Node;
struct Node {
    u8 op; /* '+', '-', '*', '/', or 0 for a number */
    f64 value;
    Node *left, *right;
};

typedef struct {
    Arena *arena;
    String8 text; /* what is not read yet */
    char const *error;
} Parser;

internal Node *parse_sum(Parser *p);

/* the next byte that isn't a space, or 0 at the end */
internal u8 peek(Parser *p) {
    p->text = Str8Trim(p->text);
    return p->text.size ? p->text.str[0] : 0;
}

internal Node *fail(Parser *p, char const *error) {
    if (!p->error)
        p->error = error;
    return 0;
}

internal Node *parse_number(Parser *p) {
    usize n = 0;
    f64 value = 0;
    for (; n < p->text.size && p->text.str[n] >= '0' && p->text.str[n] <= '9'; n++)
        value = value * 10 + (p->text.str[n] - '0');
    if (!n)
        return fail(p, "a number is missing");
    p->text = Str8Skip(p->text, n);
    Node *node = PushStruct(p->arena, Node);
    node->value = value;
    return node;
}

internal Node *parse_item(Parser *p) {
    if (peek(p) != '(')
        return parse_number(p);
    p->text = Str8Skip(p->text, 1);
    Node *inside = parse_sum(p);
    if (peek(p) != ')')
        return fail(p, "a ')' is missing");
    p->text = Str8Skip(p->text, 1);
    return inside;
}

internal Node *binary(Parser *p, u8 op, Node *left, Node *right) {
    if (!left || !right)
        return 0; /* the error is noted already */
    Node *node = PushStruct(p->arena, Node);
    node->op = op;
    node->left = left;
    node->right = right;
    return node;
}

internal Node *parse_product(Parser *p) {
    Node *left = parse_item(p);
    for (u8 op = peek(p); op == '*' || op == '/'; op = peek(p)) {
        p->text = Str8Skip(p->text, 1);
        left = binary(p, op, left, parse_item(p));
    }
    return left;
}

internal Node *parse_sum(Parser *p) {
    Node *left = parse_product(p);
    for (u8 op = peek(p); op == '+' || op == '-'; op = peek(p)) {
        p->text = Str8Skip(p->text, 1);
        left = binary(p, op, left, parse_product(p));
    }
    return left;
}

internal f64 eval(Node const *n) {
    if (!n->left || !n->right)
        return n->value;
    f64 a = eval(n->left), b = eval(n->right);
    switch (n->op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    default: return a / b;
    }
}

internal void calculate(String8 text) {
    ArenaTemp t = ScratchGet(0, 0);
    Parser p = { .arena = t.arena, .text = text };
    Node *root = parse_sum(&p);
    if (root && peek(&p))
        root = fail(&p, "something is left over");
    if (root)
        printf("%.*s = %g\n", Str8Expand(text), eval(root));
    else
        printf("%.*s: %s\n", Str8Expand(text), p.error ? p.error : "?");
    ScratchRelease(t);
}

int main(void) {
    calculate(Str8Lit("1 + 2 * 3"));
    calculate(Str8Lit("(1 + 2) * 3 / 4"));
    calculate(Str8Lit("(1 + 2"));
    calculate(Str8Lit("1 + * 2"));
    return 0;
}
