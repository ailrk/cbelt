#ifndef NUMBERS_H
#define NUMBERS_H
#include <cbelt.h>
#define NODE_NONE 0xffffffffu
typedef struct { u32 parent, next, count; } Node;
typedef struct { u32 src, src_id; u64 at_ms; } Edge;
u32 find_node(String8 name);
u32 find_id(String8 name);
u32 node_of(u32 id);
b32 is_open(u32 node);
u32 first_of(u32 a);
void split(u32 node, u32 *left, u32 *right);
u64 now_ms(void);
void sleep_ns(u64 ns);
u32 plain(u32 n);
#endif
