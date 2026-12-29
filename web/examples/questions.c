#include <cbelt.h>

#define SEAT_NONE 0xffffffffu
typedef struct {
    u32 count;
    u8 *taken COUNTED(count);
    u32 best;
} Cinema;

u32 seat_find(Cinema const *c, u32 from) {
    for (u32 i = from; i < c->count; i++)
        if (!c->taken[i])
            return i;
    return SEAT_NONE;
}
void seat_take(Cinema *c, u32 seat) {
    c->taken[seat] = 1;
}
void book_bad(Cinema *c) {
    u32 seat = seat_find(c, 0);
    c->taken[seat] = 1;    // expect: option
}
b32 book(Cinema *c) {
    u32 seat = seat_find(c, 0);
    if (seat == SEAT_NONE)
        return 0;
    seat_take(c, seat);
    return 1;
}

int file_open(char const *path);
void file_close(int fd);
usize file_size(int fd);

usize size_bad(char const *path) {
    int fd = file_open(path);
    if (fd < 0)
        return 0;
    return file_size(fd);    // expect: own
}
usize size_of(char const *path) {
    int fd = file_open(path);
    if (fd < 0)
        return 0;
    usize size = file_size(fd);
    file_close(fd);
    return size;
}

typedef struct { Arena *arena; u32 words; } Doc;
typedef struct { Doc *doc; } Editor;
Doc *doc_open(String8 path);
void doc_close(Doc *d);

u32 editor_open(Editor *e, String8 path) {
    Doc *before = e->doc;
    doc_close(e->doc);
    e->doc = doc_open(path);
    return before->words;    // expect: region
}

typedef struct { Doc *doc; Arena *arena; } Edit;

Edit edit_make(Doc *doc, Arena *arena) {
    return (Edit){ .doc = doc, .arena = arena };
}
