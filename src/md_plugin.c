#define _XOPEN_SOURCE 700
#include "md_render.h"

#include <farplug-wide.h>
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <wchar.h>

typedef struct ViewEntry {
    char *path;
    char *orig_path;
    char *base_dir;
    char *pending_anchor;
    int pending_line;
    int pending_top;
    int pending_cb_idx;
    int last_win_w;
    int pending_resize_w;
    unsigned char *folded;
    size_t folded_len;
    int editor_id;
    MdDoc doc;
    struct ViewEntry *next;
} ViewEntry;

static struct PluginStartupInfo g_info;
#define MDVIEW_HIST_MAX 64
static ViewEntry *g_entries = NULL;
typedef struct HistItem {
    char *path;
    int cur_line;
    int top_line;
} HistItem;

static HistItem g_history[MDVIEW_HIST_MAX];
static size_t g_history_len = 0;

static void history_push(const char *path, int cur_line, int top_line) {
    if (!path || !*path) return;
    if (g_history_len > 0 && strcmp(g_history[g_history_len - 1].path, path) == 0) {
        g_history[g_history_len - 1].cur_line = cur_line;
        g_history[g_history_len - 1].top_line = top_line;
        return;
    }
    if (g_history_len == MDVIEW_HIST_MAX) {
        free(g_history[0].path);
        memmove(g_history, g_history + 1, (MDVIEW_HIST_MAX - 1) * sizeof(*g_history));
        g_history_len--;
    }
    char *dup = strdup(path);
    if (dup) {
        g_history[g_history_len].path = dup;
        g_history[g_history_len].cur_line = cur_line;
        g_history[g_history_len].top_line = top_line;
        g_history_len++;
    }
}

static int history_pop(HistItem *out) {
    if (g_history_len == 0) return 0;
    *out = g_history[--g_history_len];
    return 1;
}

static int has_md_ext(const char *path) {
    if (!path) return 0;
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    return strcasecmp(dot, ".md") == 0 ||
           strcasecmp(dot, ".markdown") == 0 ||
           strcasecmp(dot, ".mdown") == 0 ||
           strcasecmp(dot, ".mkd") == 0 ||
           strcasecmp(dot, ".mkdn") == 0 ||
           strcasecmp(dot, ".mdx") == 0;
}

static char *wchar_to_utf8_dup(const wchar_t *ws, size_t wlen) {
    if (!ws) return strdup("");
    size_t cap = wlen * 4 + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    mbstate_t st;
    memset(&st, 0, sizeof(st));
    size_t pos = 0;
    char mb[MB_LEN_MAX];
    for (size_t i = 0; i < wlen; i++) {
        size_t n = wcrtomb(mb, ws[i], &st);
        if (n == (size_t)-1) {
            out[pos++] = '?';
            memset(&st, 0, sizeof(st));
        } else {
            if (pos + n + 1 > cap) {
                cap *= 2;
                char *np = realloc(out, cap);
                if (!np) {
                    free(out);
                    return NULL;
                }
                out = np;
            }
            memcpy(out + pos, mb, n);
            pos += n;
        }
    }
    out[pos] = '\0';
    return out;
}

static wchar_t *utf8_to_wchar_dup(const char *s) {
    if (!s) s = "";
    mbstate_t st;
    memset(&st, 0, sizeof(st));
    const char *p = s;
    size_t need = mbsrtowcs(NULL, &p, 0, &st);
    if (need == (size_t)-1) return wcsdup(L"");
    wchar_t *ws = calloc(need + 1, sizeof(wchar_t));
    if (!ws) return NULL;
    memset(&st, 0, sizeof(st));
    p = s;
    mbsrtowcs(ws, &p, need + 1, &st);
    return ws;
}

static char *get_editor_filename_utf8(void) {
    int need = g_info.EditorControl(ECTL_GETFILENAME, NULL);
    if (need <= 0 || need > 65536) return NULL;
    wchar_t *wbuf = calloc((size_t)need + 2, sizeof(wchar_t));
    if (!wbuf) return NULL;
    int got = g_info.EditorControl(ECTL_GETFILENAME, wbuf);
    if (got <= 0) {
        free(wbuf);
        return NULL;
    }
    wbuf[need] = L'\0';
    char *res = wchar_to_utf8_dup(wbuf, wcsnlen(wbuf, (size_t)need));
    free(wbuf);
    return res;
}

static char *canonical_path_dup(const char *path) {
    if (!path || !*path) return strdup("");
    char resolved[PATH_MAX];
    if (realpath(path, resolved) != NULL) {
        return strdup(resolved);
    }
    return strdup(path);
}

static ViewEntry *find_by_path(const char *path) {
    for (ViewEntry *e = g_entries; e; e = e->next) {
        if (strcmp(e->path, path) == 0) return e;
    }
    return NULL;
}

static unsigned char *g_next_folded = NULL;
static size_t g_next_folded_len = 0;
static int g_next_cb_idx = -1;
static int g_next_cb_off = 0;

static int calc_render_width(int win_x) {
    md_reload_config();
    int bound = g_md_right_margin;
    if (win_x <= 1) {
        return (bound >= 20) ? bound : 96;
    }
    int avail = win_x - 1;
    int w = (bound > 0 && bound < avail) ? bound : avail;
    return (w >= 20) ? w : avail;
}

static ViewEntry *find_by_id(int id) {
    for (ViewEntry *e = g_entries; e; e = e->next) {
        if (e->editor_id == id) return e;
    }
    return NULL;
}

static void remove_entry(ViewEntry *target) {
    ViewEntry **pp = &g_entries;
    while (*pp) {
        if (*pp == target) {
            *pp = target->next;
            free(target->path);
            free(target->orig_path);
            free(target->base_dir);
            free(target->pending_anchor);
            free(target->folded);
            md_doc_free(&target->doc);
            free(target);
            return;
        }
        pp = &(*pp)->next;
    }
}
static void open_view_buffer(const char *orig_name, char **lines, size_t count, int win_w) {
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    char dir[512];
    int dlen = snprintf(dir, sizeof(dir), "%s/far2l-mdview", tmp);
    if (dlen < 0 || (size_t)dlen >= sizeof(dir)) return;
    mkdir(dir, 0700);

    const char *base = strrchr(orig_name, '/');
    base = base ? base + 1 : orig_name;
    char safe[200];
    size_t si = 0;
    for (size_t i = 0; base[i] && si + 1 < sizeof(safe); i++) {
        unsigned char c = (unsigned char)base[i];
        safe[si++] = (isalnum(c) || c == '.' || c == '-' || c == '_') ? (char)c : '_';
    }
    safe[si] = '\0';

    char out_path[PATH_MAX];
    int plen = snprintf(out_path, sizeof(out_path), "%s/%s.far2l-mdview", dir, safe);
    if (plen < 0 || (size_t)plen >= sizeof(out_path)) return;

    ViewEntry *old = find_by_path(out_path);
    if (old) remove_entry(old);

    ViewEntry *ent = calloc(1, sizeof(*ent));
    if (!ent) return;
    ent->path = strdup(out_path);
    free(ent->orig_path);
    free(ent->base_dir);
    ent->orig_path = canonical_path_dup(orig_name);
    const char *canon = ent->orig_path ? ent->orig_path : orig_name;
    const char *slash = strrchr(canon, '/');
    if (slash && slash > canon) {
        ent->base_dir = strndup(canon, (size_t)(slash - canon));
    } else if (slash == canon) {
        ent->base_dir = strdup("/");
    } else {
        ent->base_dir = strdup(".");
    }
    ent->pending_line = -1;
    ent->pending_top = -1;
    ent->pending_cb_idx = -1;
    ent->editor_id = -1;
        if (g_next_folded) {
            free(ent->folded);
            ent->folded = g_next_folded;
            ent->folded_len = g_next_folded_len;
            g_next_folded = NULL;
            g_next_folded_len = 0;
        }
        if (g_next_cb_idx >= 0) {
            ent->pending_cb_idx = g_next_cb_idx;
            ent->pending_top = g_next_cb_off;
            g_next_cb_idx = -1;
            g_next_cb_off = 0;
        }
        md_set_folded_blocks(ent->folded, ent->folded_len);
    if (!ent->path ||
        md_render_doc((const char *const *)lines, count, win_w,
                      md_detect_lang(), md_detect_theme(), &ent->doc) != 0) {
        free(ent->path);
        free(ent->orig_path);
        free(ent->base_dir);
        free(ent->pending_anchor);
        free(ent->folded);
        md_doc_free(&ent->doc);
        free(ent);
        return;
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        free(ent->path);
        free(ent->orig_path);
        free(ent->base_dir);
        free(ent->pending_anchor);
        free(ent->folded);
        md_doc_free(&ent->doc);
        free(ent);
        return;
    }
    for (size_t i = 0; i < ent->doc.lines_len; i++) {
        fputs(ent->doc.lines[i].utf8, fp);
        fputc('\n', fp);
    }
    fclose(fp);

    ent->next = g_entries;
    g_entries = ent;

    char title_utf8[256];
    snprintf(title_utf8, sizeof(title_utf8), "mdview: %s", base);
    wchar_t *wpath = utf8_to_wchar_dup(out_path);
    wchar_t *wtitle = utf8_to_wchar_dup(title_utf8);
    if (wpath && wtitle) {
        DWORD flags = EF_NONMODAL | EF_IMMEDIATERETURN | EF_DELETEONLYFILEONCLOSE |
                      EF_DISABLEHISTORY | EF_LOCKED | EF_OPENMODE_RELOADIFOPEN;
        g_info.Editor(wpath, wtitle, 0, 0, -1, -1, flags, 1, 1, CP_UTF8);
    }
    free(wpath);
    free(wtitle);
}

static void view_from_editor(void) {
    struct EditorInfo ei;
    memset(&ei, 0, sizeof(ei));
    if (!g_info.EditorControl(ECTL_GETINFO, &ei) || ei.TotalLines <= 0) return;

    char *fname = get_editor_filename_utf8();
    if (!fname) fname = strdup("preview.md");
    if (!fname) return;

    char **lines = calloc((size_t)ei.TotalLines, sizeof(*lines));
    if (!lines) {
        free(fname);
        return;
    }
    for (int i = 0; i < ei.TotalLines; i++) {
        struct EditorGetString egs;
        memset(&egs, 0, sizeof(egs));
        egs.StringNumber = i;
        if (g_info.EditorControl(ECTL_GETSTRING, &egs) && egs.StringText) {
            lines[i] = wchar_to_utf8_dup(egs.StringText, (size_t)egs.StringLength);
        } else {
            lines[i] = strdup("");
        }
    }
    int width = calc_render_width(ei.WindowSizeX);
    open_view_buffer(fname, lines, (size_t)ei.TotalLines, width);

    for (int i = 0; i < ei.TotalLines; i++) free(lines[i]);
    free(lines);
    free(fname);
}

static void view_from_file_width(const char *path, int win_w) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    char **lines = NULL;
    size_t count = 0, cap = 0;
    char *buf = NULL;
    size_t bcap = 0;
    ssize_t r;
    while ((r = getline(&buf, &bcap, fp)) >= 0) {
        while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r')) buf[--r] = '\0';
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 64;
            char **np = realloc(lines, ncap * sizeof(*np));
            if (!np) break;
            lines = np;
            cap = ncap;
        }
        lines[count++] = strdup(buf);
    }
    free(buf);
    fclose(fp);

    if (count > 0) {
        open_view_buffer(path, lines, count, (win_w >= 20) ? win_w : 20);
    }
    for (size_t i = 0; i < count; i++) free(lines[i]);
    free(lines);
}

static void view_from_file(const char *path) {
    struct EditorInfo ei;
    memset(&ei, 0, sizeof(ei));
    int win_x = 0;
    if (g_info.EditorControl(ECTL_GETINFO, &ei) && ei.WindowSizeX > 0) {
        win_x = ei.WindowSizeX;
    }
    view_from_file_width(path, calc_render_width(win_x));
}

static int find_doc_anchor_line(const MdDoc *doc, const char *slug) {
    if (!doc || !slug || !slug[0]) return -1;
    for (size_t i = 0; i < doc->anchors_len; i++) {
        if (strcasecmp(doc->anchors[i].slug, slug) == 0) {
            return doc->anchors[i].line;
        }
    }
    return -1;
}

static void editor_jump_line(int line_no, int top_line) {
    struct EditorSetPosition esp;
    memset(&esp, 0, sizeof(esp));
    esp.CurLine = (line_no >= 0) ? line_no : 0;
    esp.CurPos = 0;
    esp.CurTabPos = -1;
    esp.TopScreenLine = (top_line >= 0) ? top_line : esp.CurLine;
    esp.LeftPos = 0;
    esp.Overtype = -1;
    g_info.EditorControl(ECTL_SETPOSITION, &esp);
}

static void set_pending_target(const char *src_path, const char *anchor, int line_no, int top_line) {
    char *canon = canonical_path_dup(src_path);
    for (ViewEntry *e = g_entries; e; e = e->next) {
        if (e->orig_path && canon && strcmp(e->orig_path, canon) == 0) {
            free(e->pending_anchor);
            e->pending_anchor = (anchor && anchor[0]) ? strdup(anchor) : NULL;
            e->pending_line = line_no;
            e->pending_top = top_line;
        }
    }
    free(canon);
}

static int is_remote_scheme(const char *u) {
    return (strncasecmp(u, "https://", 8) == 0) ||
           (strncasecmp(u, "http://", 7) == 0) ||
           (strncasecmp(u, "mailto:", 7) == 0);
}

static void launch_xdg_open(const char *url) {
    if (!url || !url[0] || !is_remote_scheme(url)) return;
    pid_t pid = fork();
    if (pid == 0) {
        pid_t grand = fork();
        if (grand == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) {
                dup2(dn, STDIN_FILENO);
                dup2(dn, STDOUT_FILENO);
                dup2(dn, STDERR_FILENO);
                if (dn > 2) close(dn);
            }
            char *const argv[] = { "xdg-open", (char *)url, NULL };
            execvp("xdg-open", argv);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) {
        int st = 0;
        waitpid(pid, &st, 0);
    }
}

static int open_external_url_on_line(const ViewEntry *ent, int line_no, int cur_col) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return 0;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return 0;

    char chosen[1024] = { 0 };
    const char *q = line;
    while (*q) {
        if (is_remote_scheme(q)) {
            const char *start = q;
            while (*q && !isspace((unsigned char)*q) &&
                   *q != ')' && *q != '>' && *q != ']' &&
                   *q != 0x22 && *q != 0x27) {
                q++;
            }
            size_t len = (size_t)(q - start);
            while (len > 0 && (start[len - 1] == '.' || start[len - 1] == ',' ||
                               start[len - 1] == ';' || start[len - 1] == ':')) {
                len--;
            }
            if (len > 7 && len < sizeof(chosen)) {
                int sc = (int)(start - line);
                int ec = sc + (int)len;
                if (cur_col >= sc && cur_col <= ec) {
                    memcpy(chosen, start, len);
                    chosen[len] = 0;
                    break;
                }
                if (chosen[0] == 0) {
                    memcpy(chosen, start, len);
                    chosen[len] = 0;
                }
            }
            continue;
        }
        q++;
    }
    if (chosen[0] == 0) return 0;
    launch_xdg_open(chosen);
    return 1;
}

static int toggle_all_code_folds(ViewEntry *ent, int cur_line, int top_line) {
    if (!ent || !ent->orig_path || ent->doc.code_blocks_len == 0) return 0;
    size_t n = ent->doc.code_blocks_len;
    unsigned char *nf = realloc(ent->folded, n);
    if (!nf) return 0;
    for (size_t i = ent->folded_len; i < n; i++) {
        const MdCodeBlock *cb = &ent->doc.code_blocks[i];
        nf[i] = (unsigned char)(cb->start_line == cb->end_line &&
                                cb->text && strchr(cb->text, 0x0A) != NULL);
    }
    ent->folded = nf;
    ent->folded_len = n;

    int any_open = 0;
    for (size_t i = 0; i < n; i++) {
        if (ent->folded[i] != 1) { any_open = 1; break; }
    }
    memset(ent->folded, any_open ? 1 : 2, n);

    int hit = 0;
    for (size_t i = 0; i < n; i++) {
        if (ent->doc.code_blocks[i].start_line <= cur_line) hit = (int)i;
    }
    int screen_off = ent->doc.code_blocks[hit].start_line - top_line;
    if (screen_off < 0) screen_off = 0;

    free(g_next_folded);
    g_next_folded = malloc(n);
    if (g_next_folded) {
        memcpy(g_next_folded, ent->folded, n);
        g_next_folded_len = n;
    } else {
        g_next_folded_len = 0;
    }
    g_next_cb_idx = hit;
    g_next_cb_off = screen_off;

    char *src = strdup(ent->orig_path);
    if (!src) return 0;
    struct EditorInfo ei;
    memset(&ei, 0, sizeof(ei));
    int w = 72;
    if (g_info.EditorControl(ECTL_GETINFO, &ei) && ei.WindowSizeX > 0) {
        w = calc_render_width(ei.WindowSizeX);
    }
    view_from_file_width(src, w);
    free(src);
    return 1;
}

static int toggle_code_fold_at_line(ViewEntry *ent, int line_no, int top_line) {
    if (!ent || !ent->orig_path || !ent->orig_path[0]) return 0;
    int hit = -1;
    for (size_t i = 0; i < ent->doc.code_blocks_len; i++) {
        const MdCodeBlock *cb = &ent->doc.code_blocks[i];
        if (line_no >= cb->start_line && line_no <= cb->end_line) {
            hit = (int)i;
            break;
        }
    }
    if (hit < 0) return 0;
    size_t need = ent->doc.code_blocks_len;
    if (need > ent->folded_len) {
        unsigned char *nf = realloc(ent->folded, need);
        if (!nf) return 0;
        for (size_t i = ent->folded_len; i < need; i++) {
            const MdCodeBlock *cb = &ent->doc.code_blocks[i];
            const char *st = (cb->start_line >= 0 && (size_t)cb->start_line < ent->doc.lines_len)
                                 ? ent->doc.lines[cb->start_line].utf8
                                 : NULL;
            int is_banner = (st && strstr(st, "[Space") != NULL) ||
                            (cb->start_line == cb->end_line && cb->text && strchr(cb->text, 0x0A) != NULL);
            nf[i] = (unsigned char)(is_banner ? 1 : 2);
        }
        ent->folded = nf;
        ent->folded_len = need;
    }
    {
        const MdCodeBlock *hcb = &ent->doc.code_blocks[hit];
        const char *hst = (hcb->start_line >= 0 && (size_t)hcb->start_line < ent->doc.lines_len)
                              ? ent->doc.lines[hcb->start_line].utf8
                              : NULL;
        int currently_folded = (hst && strstr(hst, "[Space") != NULL) ||
                               (hcb->start_line == hcb->end_line && hcb->text && strchr(hcb->text, 0x0A) != NULL);
        ent->folded[hit] = (unsigned char)(currently_folded ? 2 : 1);
    }
    int anchor_line = ent->doc.code_blocks[hit].start_line;
    int screen_off = anchor_line - top_line;
    if (screen_off < 0) screen_off = 0;
    free(g_next_folded);
    g_next_folded = malloc(ent->folded_len);
    if (g_next_folded) {
        memcpy(g_next_folded, ent->folded, ent->folded_len);
        g_next_folded_len = ent->folded_len;
    } else {
        g_next_folded_len = 0;
    }
    g_next_cb_idx = hit;
    g_next_cb_off = screen_off;
    char *src = strdup(ent->orig_path);
    if (!src) return 0;
    struct EditorInfo ei;
    memset(&ei, 0, sizeof(ei));
    int w = 72;
    if (g_info.EditorControl(ECTL_GETINFO, &ei) && ei.WindowSizeX > 0) {
        w = calc_render_width(ei.WindowSizeX);
    }
    view_from_file_width(src, w);
    free(src);
    return 1;
}

static int copy_code_block_at_line(const ViewEntry *ent, int line_no) {
    if (!ent || !g_info.FSF || !g_info.FSF->CopyToClipboard) return 0;
    for (size_t i = 0; i < ent->doc.code_blocks_len; i++) {
        const MdCodeBlock *cb = &ent->doc.code_blocks[i];
        if (line_no >= cb->start_line && line_no <= cb->end_line) {
            wchar_t *wtxt = utf8_to_wchar_dup(cb->text ? cb->text : "");
            if (!wtxt) return 0;
            g_info.FSF->CopyToClipboard(wtxt);
            free(wtxt);
            return 1;
        }
    }
    return 0;
}

static int utf8_char_offset(const char *s, const char *pos) {
    int col = 0;
    for (const char *q = s; q < pos && *q; q++) {
        if (((unsigned char)*q & 0xC0) != 0x80) col++;
    }
    return col;
}

static int is_bare_delim(unsigned char c) {
    return isspace(c) || c == 0x22 || c == 0x27 || c == '`' ||
           c == '(' || c == ')' || c == '[' || c == ']' ||
           c == '<' || c == '>';
}

static int find_bare_md_token(const char *line, int cur_col,
                              char *file_out, size_t file_sz,
                              char *frag_out, size_t frag_sz,
                              int *sc_out, int *ec_out) {
    const char *q = line;
    int first_ok = 0;
    while (*q) {
        while (*q && (is_bare_delim((unsigned char)*q) ||
                      *q == '.' || *q == ',' || *q == ';' ||
                      *q == ':' || *q == '!' || *q == '?')) {
            q++;
        }
        if (!*q) break;
        const char *st = q;
        while (*q && !is_bare_delim((unsigned char)*q)) q++;
        const char *en = q;
        while (en > st && (en[-1] == '.' || en[-1] == ',' || en[-1] == ';' ||
                           en[-1] == ':' || en[-1] == '!' || en[-1] == '?')) {
            en--;
        }
        size_t len = (size_t)(en - st);
        if (len > 3 && len < PATH_MAX) {
            char raw[PATH_MAX];
            memcpy(raw, st, len);
            raw[len] = 0;
            char frag[256] = { 0 };
            char *hash = strchr(raw, '#');
            if (hash) {
                snprintf(frag, sizeof(frag), "%s", hash + 1);
                *hash = 0;
            }
            if (!is_remote_scheme(raw) && strstr(raw, "://") == NULL && has_md_ext(raw)) {
                int sc = utf8_char_offset(line, st);
                int ec = utf8_char_offset(line, en) - 1;
                if (cur_col >= sc && cur_col <= ec) {
                    snprintf(file_out, file_sz, "%s", raw);
                    snprintf(frag_out, frag_sz, "%s", frag);
                    if (sc_out) *sc_out = sc;
                    if (ec_out) *ec_out = ec;
                    return 1;
                }
                if (!first_ok) {
                    snprintf(file_out, file_sz, "%s", raw);
                    snprintf(frag_out, frag_sz, "%s", frag);
                    if (sc_out) *sc_out = sc;
                    if (ec_out) *ec_out = ec;
                    first_ok = 2;
                }
            }
        }
    }
    return first_ok;
}

static int resolve_local_file(const ViewEntry *ent, const char *rel,
                              char *out, size_t out_sz) {
    if (!ent || !rel || !rel[0] || is_remote_scheme(rel) || strstr(rel, "://") != NULL) {
        return 0;
    }
    const char *bdir = (ent->base_dir && ent->base_dir[0]) ? ent->base_dir : ".";
    char cand[PATH_MAX];
    if (rel[0] == '/') {
        snprintf(cand, sizeof(cand), "%s", rel);
    } else {
        int n = snprintf(cand, sizeof(cand), "%s/%s", bdir, rel);
        if (n < 0 || (size_t)n >= sizeof(cand)) return 0;
    }
    struct stat st;
    char *canon = canonical_path_dup(cand);
    const char *use = canon ? canon : cand;
    if (stat(use, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out, out_sz, "%s", use);
        free(canon);
        return 1;
    }
    free(canon);
    if (rel[0] != '/') {
        int pn = snprintf(cand, sizeof(cand), "%s/../%s", bdir, rel);
        if (pn > 0 && (size_t)pn < sizeof(cand)) {
            canon = canonical_path_dup(cand);
            use = canon ? canon : cand;
            if (stat(use, &st) == 0 && S_ISREG(st.st_mode)) {
                snprintf(out, out_sz, "%s", use);
                free(canon);
                return 1;
            }
            free(canon);
        }
    }
    return 0;
}

static int open_local_asset_in_viewer(const ViewEntry *ent, int line_no, int cur_col) {
    if (!ent || !g_info.Viewer || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) {
        return 0;
    }
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return 0;

    char chosen[PATH_MAX] = { 0 };
    const char *scan = line;
    while ((scan = strchr(scan, '(')) != NULL) {
        const char *close = strchr(scan + 1, ')');
        if (!close) break;
        size_t len = (size_t)(close - (scan + 1));
        if (len > 0 && len < PATH_MAX) {
            char raw[PATH_MAX];
            memcpy(raw, scan + 1, len);
            raw[len] = 0;
            char *hash = strchr(raw, '#');
            if (hash) *hash = 0;
            char resolved[PATH_MAX];
            if (raw[0] && !has_md_ext(raw) &&
                resolve_local_file(ent, raw, resolved, sizeof(resolved))) {
                int prev_ec = 0;
                for (const char *bp = scan; bp > line; bp--) {
                    if (bp[-1] == ')') {
                        prev_ec = utf8_char_offset(line, bp);
                        break;
                    }
                }
                int ec = utf8_char_offset(line, close);
                if (cur_col >= prev_ec && cur_col <= ec) {
                    snprintf(chosen, sizeof(chosen), "%s", resolved);
                    break;
                }
                if (chosen[0] == 0) {
                    snprintf(chosen, sizeof(chosen), "%s", resolved);
                }
            }
        }
        scan = close + 1;
    }
    if (chosen[0] == 0) return 0;

    wchar_t *wpath = utf8_to_wchar_dup(chosen);
    if (!wpath) return 0;
    g_info.Viewer(wpath, wpath, 0, 0, -1, -1, VF_NONMODAL, CP_AUTODETECT);
    free(wpath);
    return 1;
}

static int follow_local_md_link(ViewEntry *ent, int line_no, int cur_col, int top_line) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return 0;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return 0;

    char chosen_file[PATH_MAX] = { 0 };
    char chosen_frag[256] = { 0 };
    const char *scan = line;
    while ((scan = strchr(scan, '(')) != NULL) {
        const char *close = strchr(scan + 1, ')');
        if (!close) break;
        size_t len = (size_t)(close - (scan + 1));
        if (len > 0 && len < PATH_MAX) {
            char raw[PATH_MAX];
            memcpy(raw, scan + 1, len);
            raw[len] = 0;
            char frag[256] = { 0 };
            char *hash = strchr(raw, '#');
            if (hash) {
                snprintf(frag, sizeof(frag), "%s", hash + 1);
                *hash = 0;
            }
            int is_remote = (strstr(raw, "://") != NULL) ||
                            (strncasecmp(raw, "mailto:", 7) == 0);
            int valid = !is_remote && ((raw[0] == 0 && frag[0] != 0) || has_md_ext(raw));
            if (valid) {
                int prev_ec = 0;
                for (const char *bp = scan; bp > line; bp--) {
                    if (bp[-1] == ')') { prev_ec = utf8_char_offset(line, bp); break; }
                }
                int ec = utf8_char_offset(line, close);
                if (cur_col >= prev_ec && cur_col <= ec) {
                    strcpy(chosen_file, raw);
                    strcpy(chosen_frag, frag);
                    break;
                }
                if (chosen_file[0] == 0 && chosen_frag[0] == 0) {
                    strcpy(chosen_file, raw);
                    strcpy(chosen_frag, frag);
                }
            }
        }
        scan = close + 1;
    }
    if (chosen_file[0] == 0 && chosen_frag[0] == 0) {
        if (!find_bare_md_token(line, cur_col, chosen_file, sizeof(chosen_file),
                                chosen_frag, sizeof(chosen_frag), NULL, NULL)) {
            return 0;
        }
    }

    if (chosen_file[0] == 0) {
        int dst = find_doc_anchor_line(&ent->doc, chosen_frag);
        if (dst < 0) return 0;
        if (ent->orig_path) history_push(ent->orig_path, line_no, top_line);
        editor_jump_line(dst, dst);
        return 1;
    }

    char target[PATH_MAX];
    if (chosen_file[0] == '/') {
        snprintf(target, sizeof(target), "%s", chosen_file);
    } else {
        const char *bdir = (ent->base_dir && ent->base_dir[0]) ? ent->base_dir : ".";
        int n = snprintf(target, sizeof(target), "%s/%s", bdir, chosen_file);
        if (n < 0 || (size_t)n >= sizeof(target)) return 0;
    }
    char *canon_target = canonical_path_dup(target);
    const char *open_p = canon_target ? canon_target : target;
    struct stat st;
    if ((stat(open_p, &st) != 0 || !S_ISREG(st.st_mode)) && chosen_file[0] != '/') {
        free(canon_target);
        canon_target = NULL;
        const char *bdir = (ent->base_dir && ent->base_dir[0]) ? ent->base_dir : ".";
        int pn = snprintf(target, sizeof(target), "%s/../%s", bdir, chosen_file);
        if (pn > 0 && (size_t)pn < sizeof(target)) {
            canon_target = canonical_path_dup(target);
            open_p = canon_target ? canon_target : target;
        }
    }
    if (stat(open_p, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(canon_target);
        return 0;
    }
    if (ent->orig_path) history_push(ent->orig_path, line_no, top_line);
    view_from_file(open_p);
    set_pending_target(open_p, chosen_frag, -1, -1);
    free(canon_target);
    return 1;
}

static int jump_adjacent_heading(ViewEntry *ent, int cur_line, int top_line, int dir) {
    if (!ent || ent->doc.anchors_len == 0) return 0;
    int target = -1;
    if (dir > 0) {
        for (size_t i = 0; i < ent->doc.anchors_len; i++) {
            int ln = ent->doc.anchors[i].line;
            if (ln > cur_line) {
                target = ln;
                break;
            }
        }
    } else {
        for (size_t i = ent->doc.anchors_len; i > 0; i--) {
            int ln = ent->doc.anchors[i - 1].line;
            if (ln < cur_line) {
                target = ln;
                break;
            }
        }
    }
    if (target < 0) return 1;
    if (ent->orig_path) history_push(ent->orig_path, cur_line, top_line);
    editor_jump_line(target, target);
    g_info.EditorControl(ECTL_REDRAW, NULL);
    return 1;
}

static int show_toc_menu(ViewEntry *ent, int cur_line, int top_line) {
    if (!ent || ent->doc.anchors_len == 0) return 0;
    size_t n = ent->doc.anchors_len;
    struct FarMenuItem *items = calloc(n, sizeof(*items));
    wchar_t **wtexts = calloc(n, sizeof(*wtexts));
    if (!items || !wtexts) {
        free(items);
        free(wtexts);
        return 0;
    }

    int active_idx = 0;
    for (size_t i = 0; i < n; i++) {
        const MdAnchor *a = &ent->doc.anchors[i];
        int indent = (a->level > 1) ? (a->level - 1) * 2 : 0;
        if (indent > 10) indent = 10;
        char label[256];
        memset(label, ' ', (size_t)indent);
        const char *ttl = (a->title && a->title[0]) ? a->title : a->slug;
        snprintf(label + indent, sizeof(label) - (size_t)indent, "%s", ttl);
        wtexts[i] = utf8_to_wchar_dup(label);
        items[i].Text = wtexts[i] ? wtexts[i] : L"";
        if (a->line <= cur_line) active_idx = (int)i;
    }
    items[active_idx].Selected = 1;

    MdLang lang = md_detect_lang();
    const wchar_t *hdr = (lang == MD_LANG_RU) ? L"Оглавление"
                       : (lang == MD_LANG_PL) ? L"Spis treści"
                       : L"Table of contents";
    int picked = g_info.Menu(g_info.ModuleNumber, -1, -1, 0,
                             FMENU_WRAPMODE | FMENU_AUTOHIGHLIGHT,
                             hdr, NULL, L"Contents", NULL, NULL, items, (int)n);
    if (picked >= 0 && (size_t)picked < n) {
        if (ent->orig_path) history_push(ent->orig_path, cur_line, top_line);
        int dst = ent->doc.anchors[picked].line;
        editor_jump_line(dst, dst);
    }

    for (size_t i = 0; i < n; i++) free(wtexts[i]);
    free(wtexts);
    free(items);
    return 1;
}

SHAREDSYMBOL int WINAPI GetMinFarVersionW(void) {
    return FARMANAGERVERSION;
}

SHAREDSYMBOL void WINAPI SetStartupInfoW(const struct PluginStartupInfo *info) {
    if (info) g_info = *info;
}

SHAREDSYMBOL void WINAPI GetPluginInfoW(struct PluginInfo *info) {
    static const wchar_t *const menu_en[] = { L"Markdown preview" };
    static const wchar_t *const menu_ru[] = { L"Просмотр Markdown" };
    static const wchar_t *const menu_pl[] = { L"Podgląd Markdown" };
    MdLang lang = md_detect_lang();
    memset(info, 0, sizeof(*info));
    info->StructSize = sizeof(*info);
    info->Flags = PF_EDITOR;
    info->PluginMenuStrings = (lang == MD_LANG_RU) ? menu_ru
                            : (lang == MD_LANG_PL) ? menu_pl
                            : menu_en;
    info->PluginMenuStringsNumber = 1;
    info->CommandPrefix = L"mdview";
}

SHAREDSYMBOL HANDLE WINAPI OpenPluginW(int open_from, INT_PTR item) {
    if (open_from == OPEN_COMMANDLINE && item != 0) {
        const wchar_t *warg = (const wchar_t *)item;
        while (*warg == L' ' || *warg == L'\t') warg++;
        size_t len = wcslen(warg);
        while (len > 0 && (warg[len - 1] == L' ' || warg[len - 1] == L'\t')) len--;
        if (len >= 2 && ((warg[0] == L'"' && warg[len - 1] == L'"') ||
                         (warg[0] == L'\'' && warg[len - 1] == L'\''))) {
            warg++;
            len -= 2;
        }
        if (len > 0) {
            char *path = wchar_to_utf8_dup(warg, len);
            if (path) {
                view_from_file(path);
                free(path);
            }
        }
        return INVALID_HANDLE_VALUE;
    }
    if (open_from == OPEN_EDITOR) {
        view_from_editor();
        return INVALID_HANDLE_VALUE;
    }
    if (open_from == OPEN_PLUGINSMENU) {
        struct PanelInfo pi;
        memset(&pi, 0, sizeof(pi));
        if (g_info.Control(PANEL_ACTIVE, FCTL_GETPANELINFO, 0, (LONG_PTR)&pi) &&
            pi.ItemsNumber > 0) {
            int need = g_info.Control(PANEL_ACTIVE, FCTL_GETCURRENTPANELITEM, 0, 0);
            if (need > 0) {
                struct PluginPanelItem *ppi = malloc((size_t)need);
                if (ppi && g_info.Control(PANEL_ACTIVE, FCTL_GETCURRENTPANELITEM,
                                          need, (LONG_PTR)ppi) > 0) {
                    const wchar_t *wn = ppi->FindData.lpwszFileName;
                    char *name = wchar_to_utf8_dup(wn, wn ? wcslen(wn) : 0);
                    if (name && has_md_ext(name)) {
                        view_from_file(name);
                    }
                    free(name);
                }
                free(ppi);
            }
        }
    }
    return INVALID_HANDLE_VALUE;
}

static void update_mdview_keybar(void) {
    static struct KeyBarTitles kb;
    static int inited = 0;
    if (!inited) {
        MdLang lang = md_detect_lang();
        kb.Titles[5] = (lang == MD_LANG_RU) ? L"Оглавл"
                     : (lang == MD_LANG_PL) ? L"Spis"
                     : L"TOC";
        inited = 1;
    }
    g_info.EditorControl(ECTL_SETKEYBAR, &kb);
}

static int find_hover_link_range(const ViewEntry *ent, int line_no, int cur_col,
                                 int *start_out, int *end_out, int *is_remote_out) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return 0;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return 0;

    const char *scan = line;
    while ((scan = strchr(scan, '(')) != NULL) {
        const char *close = strchr(scan + 1, ')');
        if (!close) break;
        size_t len = (size_t)(close - (scan + 1));
        if (len > 0 && len < PATH_MAX) {
            char raw[PATH_MAX];
            memcpy(raw, scan + 1, len);
            raw[len] = 0;
            int remote = is_remote_scheme(raw);
            char frag[256] = { 0 };
            char *hash = strchr(raw, '#');
            if (hash) {
                snprintf(frag, sizeof(frag), "%s", hash + 1);
                *hash = 0;
            }
            char asset_chk[PATH_MAX];
            int local = !remote && ((raw[0] == 0 && frag[0] != 0) || has_md_ext(raw) ||
                                  (raw[0] != 0 && resolve_local_file(ent, raw, asset_chk, sizeof(asset_chk))));
            if (local || remote) {
                int sc = 0;
                for (const char *bp = scan; bp > line; bp--) {
                    if (bp[-1] == ')') {
                        sc = utf8_char_offset(line, bp);
                        break;
                    }
                }
                while (line[sc] && (line[sc] == ' ' || (unsigned char)line[sc] == 0xC2)) sc++;
                int ec = utf8_char_offset(line, close);
                if (cur_col >= sc && cur_col <= ec) {
                    *start_out = sc;
                    *end_out = ec;
                    *is_remote_out = remote;
                    return 1;
                }
            }
        }
        scan = close + 1;
    }

    {
        char bf[PATH_MAX], bfr[256];
        int bsc = 0, bec = 0;
        if (find_bare_md_token(line, cur_col, bf, sizeof(bf),
                               bfr, sizeof(bfr), &bsc, &bec) == 1) {
            *start_out = bsc;
            *end_out = bec;
            *is_remote_out = 0;
            return 1;
        }
    }
    const char *q = line;
    while (*q) {
        if (is_remote_scheme(q)) {
            const char *st = q;
            while (*q && !isspace((unsigned char)*q) &&
                   *q != ')' && *q != '>' && *q != ']' &&
                   *q != 0x22 && *q != 0x27) {
                q++;
            }
            size_t len = (size_t)(q - st);
            while (len > 0 && (st[len - 1] == '.' || st[len - 1] == ',' ||
                               st[len - 1] == ';' || st[len - 1] == ':')) {
                len--;
            }
            if (len > 7) {
                int sc = utf8_char_offset(line, st);
                int ec = utf8_char_offset(line, st + len) - 1;
                if (cur_col >= sc && cur_col <= ec) {
                    *start_out = sc;
                    *end_out = ec;
                    *is_remote_out = 1;
                    return 1;
                }
            }
            continue;
        }
        q++;
    }
    return 0;
}

static void paint_hover_link(const ViewEntry *ent, int line_no, int cur_col) {
    int sc = 0, ec = 0, is_remote = 0;
    if (!find_hover_link_range(ent, line_no, cur_col, &sc, &ec, &is_remote)) return;
    struct EditorTrueColor etc;
    memset(&etc, 0, sizeof(etc));
    etc.Base.StringNumber = line_no;
    etc.Base.ColorItem = 0;
    etc.Base.StartPos = sc;
    etc.Base.EndPos = ec;
    etc.Base.Color = is_remote ? 0xE0 : 0xA0;
    uint32_t hfg = is_remote ? g_md_hover_url_fg : g_md_hover_fg;
    uint32_t hbg = is_remote ? g_md_hover_url_bg : g_md_hover_bg;
    etc.TrueColor.Fore.R = (unsigned char)((hfg >> 16) & 0xFF);
    etc.TrueColor.Fore.G = (unsigned char)((hfg >> 8) & 0xFF);
    etc.TrueColor.Fore.B = (unsigned char)(hfg & 0xFF);
    etc.TrueColor.Fore.Flags = 1;
    etc.TrueColor.Back.R = (unsigned char)((hbg >> 16) & 0xFF);
    etc.TrueColor.Back.G = (unsigned char)((hbg >> 8) & 0xFF);
    etc.TrueColor.Back.B = (unsigned char)(hbg & 0xFF);
    etc.TrueColor.Back.Flags = 1;
    g_info.EditorControl(ECTL_ADDTRUECOLOR, &etc);
}

static void paint_one_swatch(const char *line, const char *tok, size_t tok_len,
                             unsigned char r, unsigned char g, unsigned char b) {
    int luma = 299 * (int)r + 587 * (int)g + 114 * (int)b;
    unsigned char fg = (luma > 128000) ? 0x00 : 0xFF;
    if (luma < 24000) {
        if (r < 0x26) r = 0x26;
        if (g < 0x26) g = 0x26;
        if (b < 0x26) b = 0x26;
    }
    int sc = utf8_char_offset(line, tok);
    struct EditorTrueColor etc;
    memset(&etc, 0, sizeof(etc));
    etc.Base.StringNumber = -1;
    etc.Base.ColorItem = 0;
    etc.Base.StartPos = sc;
    etc.Base.EndPos = sc + (int)tok_len - 1;
    etc.Base.Color = (luma > 128000) ? 0xF0 : 0x0F;
    etc.TrueColor.Fore.R = fg;
    etc.TrueColor.Fore.G = fg;
    etc.TrueColor.Fore.B = fg;
    etc.TrueColor.Fore.Flags = 1;
    etc.TrueColor.Back.R = r;
    etc.TrueColor.Back.G = g;
    etc.TrueColor.Back.B = b;
    etc.TrueColor.Back.Flags = 1;
    (void)etc;
}

static void emit_swatch(int line_no, const char *line, const char *tok, size_t tok_len,
                        unsigned char r, unsigned char g, unsigned char b) {
    int luma = 299 * (int)r + 587 * (int)g + 114 * (int)b;
    unsigned char fg = (luma > 128000) ? 0x00 : 0xFF;
    if (luma < 24000) {
        if (r < 0x26) r = 0x26;
        if (g < 0x26) g = 0x26;
        if (b < 0x26) b = 0x26;
    }
    int sc = utf8_char_offset(line, tok);
    struct EditorTrueColor etc;
    memset(&etc, 0, sizeof(etc));
    etc.Base.StringNumber = line_no;
    etc.Base.ColorItem = 0;
    etc.Base.StartPos = sc;
    etc.Base.EndPos = sc + (int)tok_len - 1;
    etc.Base.Color = (luma > 128000) ? 0xF0 : 0x0F;
    etc.TrueColor.Fore.R = fg;
    etc.TrueColor.Fore.G = fg;
    etc.TrueColor.Fore.B = fg;
    etc.TrueColor.Fore.Flags = 1;
    etc.TrueColor.Back.R = r;
    etc.TrueColor.Back.G = g;
    etc.TrueColor.Back.B = b;
    etc.TrueColor.Back.Flags = 1;
    g_info.EditorControl(ECTL_ADDTRUECOLOR, &etc);
}

static void paint_hex_swatches(const ViewEntry *ent, int line_no) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return;
    (void)paint_one_swatch;

    const char *q = line;
    while (*q) {
        if (*q == '#' && (q == line || !isxdigit((unsigned char)q[-1]))) {
            size_t hd = 0;
            while (isxdigit((unsigned char)q[1 + hd])) hd++;
            if (hd == 6) {
                char hex[7];
                memcpy(hex, q + 1, 6);
                hex[6] = 0;
                unsigned long rgb = strtoul(hex, NULL, 16);
                emit_swatch(line_no, line, q, 7,
                            (unsigned char)((rgb >> 16) & 0xFF),
                            (unsigned char)((rgb >> 8) & 0xFF),
                            (unsigned char)(rgb & 0xFF));
                q += 7;
                continue;
            }
            if (hd == 3) {
                char hex[7] = { q[1], q[1], q[2], q[2], q[3], q[3], 0 };
                unsigned long rgb = strtoul(hex, NULL, 16);
                emit_swatch(line_no, line, q, 4,
                            (unsigned char)((rgb >> 16) & 0xFF),
                            (unsigned char)((rgb >> 8) & 0xFF),
                            (unsigned char)(rgb & 0xFF));
                q += 4;
                continue;
            }
        }
        if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X') &&
            (q == line || !isalnum((unsigned char)q[-1]))) {
            size_t hd = 0;
            while (isxdigit((unsigned char)q[2 + hd])) hd++;
            if (hd == 6) {
                char hex[7];
                memcpy(hex, q + 2, 6);
                hex[6] = 0;
                unsigned long rgb = strtoul(hex, NULL, 16);
                emit_swatch(line_no, line, q, 8,
                            (unsigned char)((rgb >> 16) & 0xFF),
                            (unsigned char)((rgb >> 8) & 0xFF),
                            (unsigned char)(rgb & 0xFF));
                q += 8;
                continue;
            }
        }
        q++;
    }
}

static void paint_fold_banner_preview(const ViewEntry *ent, int line_no) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line || strstr(line, "▶ [СВЁРНУТО]") == NULL) return;
    if (strstr(line, "[Space — развернуть]") == NULL &&
        strstr(line, "[Space — unfold]") == NULL) {
        return;
    }
    int tot = utf8_char_offset(line, line + strlen(line));
    if (tot <= 0) return;
    struct EditorTrueColor etc;
    memset(&etc, 0, sizeof(etc));
    etc.Base.StringNumber = line_no;
    etc.Base.ColorItem = 0;
    etc.Base.StartPos = 0;
    etc.Base.EndPos = tot - 1;
    etc.Base.Color = 0xE0;
    etc.TrueColor.Fore.R = (unsigned char)((g_md_fold_fg >> 16) & 0xFF);
    etc.TrueColor.Fore.G = (unsigned char)((g_md_fold_fg >> 8) & 0xFF);
    etc.TrueColor.Fore.B = (unsigned char)(g_md_fold_fg & 0xFF);
    etc.TrueColor.Fore.Flags = 1;
    etc.TrueColor.Back.R = (unsigned char)((g_md_fold_bg >> 16) & 0xFF);
    etc.TrueColor.Back.G = (unsigned char)((g_md_fold_bg >> 8) & 0xFF);
    etc.TrueColor.Back.B = (unsigned char)(g_md_fold_bg & 0xFF);
    etc.TrueColor.Back.Flags = 1;
    g_info.EditorControl(ECTL_ADDTRUECOLOR, &etc);
}

SHAREDSYMBOL int WINAPI ProcessEditorEventW(int event, void *param) {
    (void)param;
    if (!g_entries) return 0;
    struct EditorInfo ei;
    memset(&ei, 0, sizeof(ei));
    if (!g_info.EditorControl(ECTL_GETINFO, &ei)) return 0;

    if (event == EE_CLOSE) {
        ViewEntry *ent = find_by_id(ei.EditorID);
        if (ent) remove_entry(ent);
        return 0;
    }
    if (event != EE_REDRAW) return 0;

    ViewEntry *ent = find_by_id(ei.EditorID);
    if (!ent) {
        char *fn = get_editor_filename_utf8();
        if (fn) {
            ent = find_by_path(fn);
            if (ent) {
                ent->editor_id = ei.EditorID;
                int dst_line = 0, dst_top = 0;
                if (ent->pending_cb_idx >= 0 &&
                    (size_t)ent->pending_cb_idx < ent->doc.code_blocks_len) {
                    dst_line = ent->doc.code_blocks[ent->pending_cb_idx].start_line;
                    int off = (ent->pending_top >= 0) ? ent->pending_top : 0;
                    dst_top = (dst_line > off) ? (dst_line - off) : 0;
                    ent->pending_cb_idx = -1;
                    ent->pending_top = -1;
                } else if (ent->pending_line >= 0) {
                    dst_line = ent->pending_line;
                    dst_top = (ent->pending_top >= 0) ? ent->pending_top : dst_line;
                    ent->pending_line = -1;
                    ent->pending_top = -1;
                } else if (ent->pending_anchor) {
                    int al = find_doc_anchor_line(&ent->doc, ent->pending_anchor);
                    if (al >= 0) { dst_line = al; dst_top = al; }
                    free(ent->pending_anchor);
        free(ent->folded);
                    ent->pending_anchor = NULL;
                }
                editor_jump_line(dst_line, dst_top);
                if (ent->doc.painted && ent->doc.lines_len > 0) {
                    memset(ent->doc.painted, 0, ent->doc.lines_len);
                }
                g_info.EditorControl(ECTL_REDRAW, NULL);
            }
            free(fn);
        }
    }
    if (!ent) return 0;

    update_mdview_keybar();

    int first = ei.TopScreenLine;
    int last = first + ei.WindowSizeY;
    if (first < 0) first = 0;
    if ((size_t)last >= ent->doc.lines_len) last = (int)ent->doc.lines_len - 1;

    for (int ln = first; ln <= last; ln++) {
        const MdLine *ml = &ent->doc.lines[ln];
        for (size_t s = 0; s < ml->spans_len; s++) {
            unsigned char attr = ml->spans[s].attr;
            unsigned char fg = attr & 0x0F;
            unsigned char bg = (attr >> 4) & 0x0F;
            struct EditorTrueColor etc;
            memset(&etc, 0, sizeof(etc));
            etc.Base.StringNumber = ln;
            etc.Base.ColorItem = 0;
            etc.Base.StartPos = ml->spans[s].start;
            etc.Base.EndPos = ml->spans[s].end;
            etc.Base.Color = (int)attr;
            uint32_t frgb = ml->spans[s].fg_rgb;
            uint32_t brgb = ml->spans[s].bg_rgb;
            (void)fg;
            (void)bg;
            etc.TrueColor.Fore.R = (unsigned char)((frgb >> 16) & 0xFF);
            etc.TrueColor.Fore.G = (unsigned char)((frgb >> 8) & 0xFF);
            etc.TrueColor.Fore.B = (unsigned char)(frgb & 0xFF);
            etc.TrueColor.Fore.Flags = 1;
            etc.TrueColor.Back.R = (unsigned char)((brgb >> 16) & 0xFF);
            etc.TrueColor.Back.G = (unsigned char)((brgb >> 8) & 0xFF);
            etc.TrueColor.Back.B = (unsigned char)(brgb & 0xFF);
            etc.TrueColor.Back.Flags = 1;
            g_info.EditorControl(ECTL_ADDTRUECOLOR, &etc);
        }
    }
    for (int hln = first; hln <= last; hln++) { paint_hex_swatches(ent, hln); paint_fold_banner_preview(ent, hln); }
    paint_hover_link(ent, ei.CurLine, ei.CurPos);
    return 0;
}

SHAREDSYMBOL int WINAPI ProcessEditorInputW(const INPUT_RECORD *rec) {
    if (!rec || rec->EventType != KEY_EVENT || !rec->Event.KeyEvent.bKeyDown) return 0;
    const KEY_EVENT_RECORD *ke = &rec->Event.KeyEvent;
    int alt = (ke->dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
    int other = (ke->dwControlKeyState &
                 (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | SHIFT_PRESSED)) != 0;
    int ctrl = (ke->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
    int shift = (ke->dwControlKeyState & SHIFT_PRESSED) != 0;
    if (((ke->wVirtualKeyCode == 'R' || ke->wVirtualKeyCode == VK_F5) &&
         !alt && !ctrl && !shift)) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && ent->orig_path && ent->orig_path[0]) {
                char *src = strdup(ent->orig_path);
                if (src) {
                    int w = calc_render_width(ei.WindowSizeX);
                    view_from_file_width(src, w);
                    free(src);
                    return 1;
                }
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_SPACE && shift && !alt && !ctrl) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && toggle_all_code_folds(ent, ei.CurLine, ei.TopScreenLine)) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_SPACE && !alt && !ctrl && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && toggle_code_fold_at_line(ent, ei.CurLine, ei.TopScreenLine)) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == 'Y' && ctrl && !alt && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && copy_code_block_at_line(ent, ei.CurLine)) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_F1 && !alt && !ctrl && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei) && find_by_id(ei.EditorID)) {
            wchar_t hdir[PATH_MAX];
            wcsncpy(hdir, g_info.ModuleName, PATH_MAX - 1);
            hdir[PATH_MAX - 1] = 0;
            wchar_t *sl = wcsrchr(hdir, L'/');
            if (sl) *sl = 0;
            g_info.ShowHelp(hdir, L"Contents", FHELP_SELFHELP);
            return 1;
        }
    }
    int is_alt = (ke->dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
    int is_ctrl = (ke->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
    int is_shift = (ke->dwControlKeyState & SHIFT_PRESSED) != 0;
    if (ke->bKeyDown &&
        (ke->wVirtualKeyCode == VK_UP || ke->wVirtualKeyCode == VK_DOWN) &&
        ((is_alt && !is_ctrl) || (is_ctrl && !is_alt)) && !is_shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            int dir = (ke->wVirtualKeyCode == VK_DOWN) ? 1 : -1;
            if (ent && jump_adjacent_heading(ent, ei.CurLine, ei.TopScreenLine, dir)) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_F6 && !alt && !ctrl && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && show_toc_menu(ent, ei.CurLine, ei.TopScreenLine)) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_BACK && !alt && !ctrl && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei) && find_by_id(ei.EditorID)) {
            HistItem prev = { 0 };
            if (history_pop(&prev)) {
                ViewEntry *cur_ent = find_by_id(ei.EditorID);
                if (cur_ent && cur_ent->orig_path &&
                    strcmp(cur_ent->orig_path, prev.path) == 0) {
                    editor_jump_line(prev.cur_line, prev.top_line);
                } else {
                    view_from_file(prev.path);
                    set_pending_target(prev.path, NULL, prev.cur_line, prev.top_line);
                }
                free(prev.path);
                return 1;
            }
        }
    }
    if ((ke->wVirtualKeyCode == VK_RETURN && !alt && !ctrl && !shift) ||
        (ke->wVirtualKeyCode == VK_OEM_6 && ctrl && !alt && !shift)) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            ViewEntry *ent = find_by_id(ei.EditorID);
            if (ent && (follow_local_md_link(ent, ei.CurLine, ei.CurPos, ei.TopScreenLine) ||
                        open_local_asset_in_viewer(ent, ei.CurLine, ei.CurPos) ||
                        open_external_url_on_line(ent, ei.CurLine, ei.CurPos))) {
                return 1;
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_F3 && alt && !other) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei)) {
            char *fn = get_editor_filename_utf8();
            int ok = fn && has_md_ext(fn);
            free(fn);
            if (ok) {
                view_from_editor();
                return 1;
            }
        }
    }
    return 0;
}

SHAREDSYMBOL void WINAPI ExitFARW(void) {
    while (g_entries) remove_entry(g_entries);
    while (g_history_len > 0) free(g_history[--g_history_len].path);
}
