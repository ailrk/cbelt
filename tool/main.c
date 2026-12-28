/*
 * cbelt lint [--pretty | --plain] FILE.c... [-- CLANG-ARGS]
 *
 * --pretty: colours, and the source; so in a terminal. --plain: a line each.
 *
 * Exit code: 0 nothing found, 1 something found, 2 it could not look.
 *
 * Each file is parsed as a compiler would. What is looked at: the file and
 * all it includes that themselves include cbelt.h. Signatures stand in `//@`
 * comments, or in X.cbelt beside X.h or X.c.
 */
#define _GNU_SOURCE /* popen */
#include "brand.h"
#include "kind.h"
#include "lint.h"
#include "own.h"
#include "source.h"
#include "tell.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "libclang's interface: raw pointers, callbacks with void *"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* false: it could not be parsed */
internal b32 lint_file(Lint *l, CXIndex index, char const *path, char const *const *args, int nargs) {
    l->path = clean_path(l->arena, Str8C(path));
    unsigned options = CXTranslationUnit_DetailedPreprocessingRecord;
    enum CXErrorCode err = clang_parseTranslationUnit2(index, path, args, nargs, 0, 0, options, &l->tu);
    if (err != CXError_Success) {
        fprintf(stderr, "cbelt: %s: clang could not read it\n", path);
        return b_false;
    }
    b32 ok = b_true;
    for (unsigned i = 0; i < clang_getNumDiagnostics(l->tu); i++) {
        CXDiagnostic d = clang_getDiagnostic(l->tu, i);
        if (clang_getDiagnosticSeverity(d) >= CXDiagnostic_Error) {
            String8 s = cx_string(l->arena, clang_formatDiagnostic(d, clang_defaultDiagnosticDisplayOptions()));
            fprintf(stderr, "%.*s\n", Str8Expand(s));
            ok = b_false;
        }
        clang_disposeDiagnostic(d);
    }
    if (ok) {
        CXCursor root = clang_getTranslationUnitCursor(l->tu);
        clang_visitChildren(root, gather, l);
        SourceFile *main_file = file_of(l, clang_getFile(l->tu, path));
        if (main_file && !main_file->opted)
            fprintf(stderr, "cbelt: %s does not include cbelt.h itself: not looked at\n", path);
        for (SourceFile *f = l->files; f; f = f->next) {
            read_cbelt_file(l, f);
            if (f->opted || f->library || f->beside)
                read_tokens(l, f);
        }
        clang_visitChildren(root, bind_sigs, l);
        for (SigNode *n = l->sigs; n; n = n->next)
            if (n->sig.kind == Sig_Val && !n->bound && !n->absent && !n->sig.error.size)
                report_at(l, n->file, n->line, n->col, "signature", Str8Lit("no function of that name here"));
        Lint_Rules(l);
        Kind_Check(l);
        BrandFacts facts = Brand_Check(l);
        Own_Check(l, facts);
        Kind_CheckUnused(l);
    }
    clang_disposeTranslationUnit(l->tu);
    return ok;
}

/* where the compiler finds its own headers and libc's: it says so itself */
internal void system_includes(Arena *arena, String8List *args) {
    char const *cc = getenv("CBELT_CLANG");
    char *cmd = Str8CStr(arena, Str8F(arena, "%s -E -x c -v /dev/null 2>&1 >/dev/null", cc ? cc : "clang"));
    FILE *f = popen(cmd, "r");
    if (!f)
        return;
    char line[4096];
    b32 in = b_false;
    while (fgets(line, sizeof(line), f)) {
        String8 s = Str8C(line);
        if (Str8HasPrefix(s, Str8Lit("#include <...>"))) {
            in = b_true;
        } else if (Str8HasPrefix(s, Str8Lit("End of search"))) {
            in = b_false;
        } else if (in) {
            Str8ListPush(arena, args, Str8Lit("-isystem"));
            Str8ListPush(arena, args, Str8Copy(arena, Str8Trim(s)));
        }
    }
    pclose(f);
}

internal int usage(void) {
    fprintf(stderr, "usage: cbelt lint [--pretty | --plain] FILE.c... [-- CLANG-ARGS]\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc < 3 || strcmp(argv[1], "lint") != 0)
        return usage();
    Arena *all = ArenaAlloc(GB(4));
    TellStyle style = Tell_DefaultStyle();
    int files_start = 2;
    for (; files_start < argc; files_start++) {
        if (strcmp(argv[files_start], "--pretty") == 0)
            style = Tell_Pretty;
        else if (strcmp(argv[files_start], "--plain") == 0)
            style = Tell_Plain;
        else
            break;
    }
    int files_end = files_start;
    while (files_end < argc && strcmp(argv[files_end], "--") != 0)
        files_end++;
    if (files_end == files_start)
        return usage();

    String8List list = { 0 };
    for (int i = files_end + 1; i < argc; i++) {
        String8 a = Str8C(argv[i]);
        if (has_substr(a, Str8Lit("CBELT_UNSAFE"))) {
            fprintf(stderr, "cbelt: CBELT_UNSAFE belongs in the file it is for, not in the arguments\n");
            return 2;
        }
        Str8ListPush(all, &list, a);
    }
    system_includes(all, &list);
    char const **args = PushArray(all, char const *, list.node_count + 1);
    int nargs = 0;
    for (String8Node *n = list.first; n; n = n->next)
        args[nargs++] = Str8CStr(all, n->string);

    CXIndex index = clang_createIndex(0, 0);
    Lint total = { .all = all };
    int unread = 0;
    Arena *arena = ArenaAlloc(GB(4));
    for (int i = files_start; i < files_end; i++) {
        Lint l = { .all = all,
                   .arena = arena,
                   .findings = total.findings,
                   .seen = total.seen,
                   .counted = total.counted,
                   .found = total.found,
                   .unsafe_lines = total.unsafe_lines,
                   .unsafe_ranges = total.unsafe_ranges };
        if (!lint_file(&l, index, argv[i], args, nargs))
            unread++;
        total = l;
        ArenaClear(arena);
    }
    clang_disposeIndex(index);
    /* "nothing found" would be untrue of a file that was not looked at */
    if (!unread || total.found)
        Tell_All(&total, style);
    if (unread)
        fprintf(stderr, "cbelt: %d of %d files could not be read, and were not looked at\n", unread,
                files_end - files_start);
    return unread ? 2 : total.found ? 1 : 0;
}
