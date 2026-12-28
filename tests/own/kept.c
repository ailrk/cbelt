/* lopan 0.9.0 kept a file's text where the project keeps it, which clears that when a
 * source sends its index again: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_short.h>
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
