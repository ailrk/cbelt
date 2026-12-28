/* The strokes of a drawing. Each has points that grow, and the last can be undone. */
#include <cbelt.h>
#include <stdio.h>

typedef struct { i32 x, y; } Point;
CBELT_SLICE(PointSlice, Point);
CBELT_HEAP_ARRAY(Points, PointSlice, Point);

typedef struct Stroke Stroke;
struct Stroke {
    Stroke *before;
    Points points;
};
typedef struct { Stroke *last; } Sketch;

static void begin_stroke(Sketch *s) {
    Stroke *stroke = HeapNew(Stroke);
    stroke->before = s->last;
    s->last = stroke;
}

static void draw_to(Sketch *s, i32 x, i32 y) {
    if (s->last)
        PointsPush(&s->last->points, (Point){ x, y });
}

static b32 undo(Sketch *s) {
    Stroke *stroke = s->last;
    if (!stroke)
        return 0;
    s->last = stroke->before;
    PointsRelease(&stroke->points);
    HeapRelease(stroke);
    return 1;
}

static void print(Sketch const *s) {
    u32 strokes = 0;
    usize points = 0;
    for (Stroke const *at = s->last; at; at = at->before) {
        strokes++;
        points += at->points.count;
    }
    printf("%u strokes, %zu points\n", strokes, (size_t)points);
}

int main(void) {
    Sketch s = { 0 };
    begin_stroke(&s);
    for (i32 i = 0; i < 100; i++)
        draw_to(&s, i, i);
    begin_stroke(&s);
    draw_to(&s, 5, 0);
    print(&s);
    undo(&s);
    print(&s);
    while (undo(&s)) {
    }
    print(&s);
    return 0;
}
