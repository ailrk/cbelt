/* A view keeps a file's text where the project keeps it, and the project clears that when
 * it is loaded again. Marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
typedef struct { Arena *kept; } Project;
//@ type Project ('p : region)
//@ Project.kept : own Arena 'p ptr 'p
typedef struct { String8 text; } FileText;
//@ type FileText ('r : region)
//@ FileText.text : String8 'r
typedef struct { Arena *ix_arena; Project *proj; } View;
//@ type View ('r : region) ('p : region)
//@ View.ix_arena : own Arena 'r ptr 'r
//@ View.proj : Project 'p ptr 'p
//@ Proj_Text : Project 'p ptr -> String8 'a -> String8 'p
String8 Proj_Text(Project *p, String8 path);
//@ Proj_Refresh : clears Project 'p ptr -> unit
void Proj_Refresh(Project *p);
//@ look : String8 'a -> unit
void look(String8 s);
//@ file_text_held : View 'r 'p ptr -> String8 'a -> FileText 'r ptr -> unit
void file_text_held(View *v, String8 id, FileText *ft) {
    ft->text = Proj_Text(v->proj, id);    // expect: region
}
//@ file_text_copied : View 'r 'p ptr -> String8 'a -> FileText 'r ptr -> unit
void file_text_copied(View *v, String8 id, FileText *ft) {
    ft->text = Str8Copy(v->ix_arena, Proj_Text(v->proj, id));
}
//@ in_one_go : clears View 'r 'p ptr -> String8 'a -> unit
void in_one_go(View *v, String8 id) {
    String8 t = Proj_Text(v->proj, id);
    Proj_Refresh(v->proj);
    look(t);                              // expect: region
}

/* one project, closed through the field that owns it, and what else pointed to it */
//@ Proj_Open : u32 -> own Project 'p ptr 'p
Project *Proj_Open(u32 n);
//@ Proj_Close : own Project 'p ptr option -> unit
void Proj_Close(Project *p);
//@ count : Project 'p ptr -> u32
u32 count(Project *p);
typedef struct { Project *now, *before; u32 flags; } Session;
//@ heap type Session ('p : region)
//@ Session.now : own Project 'p ptr 'p option
//@ Session.before : own Project 'p ptr 'p option
//@ handed_in : clears Session 'p ptr -> Project 'p ptr 'p -> u32
u32 handed_in(Session *s, Project *p) {
    Project *q = Proj_Open(1);
    Proj_Close(s->now);
    s->now = q;
    return count(p) + count(q);           // expect: region
}
//@ looked_at : clears Session 'p ptr -> u32
u32 looked_at(Session *s) {
    Project *p = s->now;
    if (!p)
        return 0;
    Proj_Close(s->now);
    s->now = Proj_Open(1);
    return count(p);                      // expect: region
}
//@ the_other : clears Session 'p ptr -> u32
u32 the_other(Session *s) {
    Project *p = s->before;
    Proj_Close(s->now);
    s->now = 0;
    return p ? count(p) + s->flags : 0;
}
//@ somewhere_else : clears Session 'p ptr -> Project 'q ptr -> u32
u32 somewhere_else(Session *s, Project *p) {
    Proj_Close(s->now);
    s->now = 0;
    return count(p);
}
/* a state of any type, as a table of functions wants it */
//@ session_state : u32 -> own Session 's ptr 's
void *session_state(u32 flags) {
    Session *s = HeapNew(Session);
    s->flags = flags;
    return s;
}
/* 0: nothing is cleared */
//@ told : clears Project 'p ptr option -> u32
u32 told(Project *why);
//@ told_nothing : unit -> u32
u32 told_nothing(void) {
    return told(0);
}
