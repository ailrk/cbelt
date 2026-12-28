#ifndef IDS_H
#define IDS_H
#include <cbelt.h>
typedef struct { u8 b[32]; } Hash;
CBELT_SLICE(HashSlice, Hash);
CBELT_ARRAY(HashArray, HashSlice, Hash);
typedef struct { Hash tree; HashSlice parents; u32 time; } Commit;
typedef struct Link Link;
struct Link { Link *next; Hash id; };
typedef enum { Is_Commit = 'C', Is_Tree, Is_Chunk } Is;
typedef enum { Odd_One, Odd_Two } Odd;
Hash store(Is kind, u32 n);
u32 load(Hash id, Is want);
Is is_what(Hash id);
Commit read_commit(Hash id);
u32 read_tree(Hash id);
b32 same(Hash a, Hash b);
b32 find(String8 name, Hash *out);
u32 kind_of(Hash id);
void put(Hash const *ids, u32 n);
void fill(Hash *ids, u32 n);
void keep(void *anything);
#endif
