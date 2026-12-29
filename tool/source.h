#ifndef SOURCE_H
#define SOURCE_H

/* A file as clang reads it, and what cbelt has to say about it: the files it
 * is made of, their signatures and unsafe ranges, and how something is said.
 * What is looked for in it is in lint.c. */

#include "sig.h"
#include <cbelt.h>
#include "names.h"

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#include <clang-c/Index.h>

typedef struct UnsafeRange UnsafeRange;
struct UnsafeRange {
    UnsafeRange *next;
    u32 line0, line1; /* the #define's, the #undef's (or past the end) */
};

typedef struct SourceFile SourceFile;
struct SourceFile {
    SourceFile *next;
    CXFile file;
    String8 name;
    b32 opted;   /* it includes cbelt.h itself */
    b32 library; /* it is cbelt.h */
    b32 beside;  /* there is an X.cbelt for it */
    UnsafeRange *unsafe;
    u32 unsafe_lines;
};

typedef struct SigNode SigNode;
struct SigNode {
    SigNode *next;
    Sig sig;
    String8 text;
    String8 file;
    u32 line, col;
    b32 bound;  /* a declaration was found for it */
    b32 absent; /* it may be of a function not seen here: X.cbelt is for X.h and X.c */
};

/* typedefs, and structs by their tag: `struct X` */
typedef struct NamedType NamedType;
struct NamedType {
    NamedType *next;
    String8 name;
    CXType type;
    CXCursor at;
};

/* #define CBELT_UNSAFE that the preprocessor really read, not under #if 0 */
typedef struct DefineNode DefineNode;
struct DefineNode {
    DefineNode *next;
    CXFile file;
    u32 line;
};

typedef struct Seen Seen;
struct Seen {
    Seen *next;
    String8 text;
};

/* something wrong, told at the end (tell.h). In what are MARK_WANT, MARK_HAVE
 * and MARK_END around types, for who shows them in colour */
typedef struct Finding Finding;
struct Finding {
    Finding *next;
    String8 file;
    u32 line, col;
    String8 rule, what;
};
#define MARK_WANT "\x01"
#define MARK_HAVE "\x02"
#define MARK_END  "\x03"

typedef struct {
    Arena *all;   /* over all files: what was said already */
    Arena *arena; /* this file's */
    CXTranslationUnit tu;
    String8 path; /* the file itself, not what it includes */
    SourceFile *files;
    SigNode *sigs;
    NamedType *types;
    DefineNode *defines;
    Finding *findings;
    Seen *seen, *counted;
    Seen *cbelt_files;   /* read for this file */
    Seen *skipped_names; /* in what an #if left out: a signature may be of one of them */
    Seen *unsigned_functions;
    Seen *structs; /* looked at */
    u32 found, unsafe_lines, unsafe_ranges;
} Lint;

/* where something lands: file 0 is nowhere, a compiler's own */
typedef struct {
    SourceFile *file;
    u32 line, col;
} Place;

typedef struct {
    CXCursor v[4];
    u32 count;
} Children;

String8 cx_string(Arena *arena, CXString s);
b32 has_substr(String8 s, String8 what);
b32 first_time(Arena *arena, Seen **seen, String8 text);
void report_at(Lint *l, String8 file, u32 line, u32 col, char const *rule, String8 what);
String8 clean_path(Arena *arena, String8 path);
SourceFile *file_of(Lint *l, CXFile file);
Place place_of(Lint *l, CXSourceLocation loc);
b32 spelled_in_library(Lint *l, CXSourceLocation loc);
b32 made_by_library(Lint *l, CXCursor fn);
b32 is_unsafe(SourceFile *f, u32 line);
void report(Lint *l, CXCursor c, char const *rule, String8 what);
String8 read_file(Arena *arena, String8 path, b32 *there);
void read_cbelt_file(Lint *l, SourceFile *f);
void read_tokens(Lint *l, SourceFile *f);
/* a signature of something that isn't here, and nothing says why */
b32 is_of_nothing(Lint *l, SigNode *n);
b32 is_int(CXType t);
b32 same_type(CXType a, CXType b);
/* is c what `name` is in C? For a newtype, any of those it is made of */
b32 names_type(Lint *l, String8 name, CXType c);
b32 matches(Lint *l, SigType *t, CXType c, b32 top);
String8 type_said(Arena *arena, CXType c, b32 pointee);
/* empty: it isn't written in one way only */
String8 Path_Of(Lint *l, CXCursor c);
/* is path what `outer` is, or in it: r.packs.lock, of r.packs */
b32 Path_IsIn(String8 path, String8 outer);
SigNode *find_sig(Lint *l, String8 name);
Children children_of(CXCursor c);
CXCursor strip(CXCursor c);
b32 is_zero(CXCursor c);
b32 is_pointer(CXType t);
enum CXChildVisitResult gather(CXCursor c, CXCursor parent, CXClientData data);
enum CXChildVisitResult bind_sigs(CXCursor c, CXCursor parent, CXClientData data);

#undef CBELT_UNSAFE

#endif /* SOURCE_H */
