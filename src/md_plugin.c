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
#include <wchar.h>

typedef struct ViewEntry {
    char *path;
    char *orig_path;
    char *base_dir;
    int editor_id;
    MdDoc doc;
    struct ViewEntry *next;
} ViewEntry;

static struct PluginStartupInfo g_info;
#define MDVIEW_HIST_MAX 64
static ViewEntry *g_entries = NULL;
static char *g_history[MDVIEW_HIST_MAX];
static size_t g_history_len = 0;

static void history_push(const char *path) {
    if (!path || !*path) return;
    if (g_history_len > 0 && strcmp(g_history[g_history_len - 1], path) == 0) return;
    if (g_history_len == MDVIEW_HIST_MAX) {
        free(g_history[0]);
        memmove(g_history, g_history + 1, (MDVIEW_HIST_MAX - 1) * sizeof(*g_history));
        g_history_len--;
    }
    char *dup = strdup(path);
    if (dup) g_history[g_history_len++] = dup;
}

static char *history_pop(void) {
    if (g_history_len == 0) return NULL;
    return g_history[--g_history_len];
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
    ent->editor_id = -1;
    if (!ent->path ||
        md_render_doc((const char *const *)lines, count, win_w,
                      md_detect_lang(), md_detect_theme(), &ent->doc) != 0) {
        free(ent->path);
        free(ent->orig_path);
        free(ent->base_dir);
        md_doc_free(&ent->doc);
        free(ent);
        return;
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        free(ent->path);
        free(ent->orig_path);
        free(ent->base_dir);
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
    int width = (ei.WindowSizeX > 48) ? ei.WindowSizeX - 7 : 72;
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
        open_view_buffer(path, lines, count, (win_w > 48) ? win_w : 96);
    }
    for (size_t i = 0; i < count; i++) free(lines[i]);
    free(lines);
}

static void view_from_file(const char *path) {
    view_from_file_width(path, 96);
}

static int follow_local_md_link(ViewEntry *ent, int line_no, int cur_col) {
    if (!ent || line_no < 0 || (size_t)line_no >= ent->doc.lines_len) return 0;
    const char *line = ent->doc.lines[line_no].utf8;
    if (!line) return 0;

    char chosen[PATH_MAX];
    chosen[0] = '\0';
    const char *scan = line;
    while ((scan = strchr(scan, '(')) != NULL) {
        const char *close = strchr(scan + 1, ')');
        if (!close) break;
        size_t len = (size_t)(close - (scan + 1));
        if (len > 0 && len < sizeof(chosen)) {
            char raw[PATH_MAX];
            memcpy(raw, scan + 1, len);
            raw[len] = '\0';
            char *hash = strchr(raw, '#');
            if (hash) *hash = '\0';
            int is_remote = (strstr(raw, "://") != NULL) ||
                            (strncasecmp(raw, "mailto:", 7) == 0);
            if (!is_remote && has_md_ext(raw)) {
                int start_col = (int)(scan - line);
                int end_col = (int)(close - line);
                if (cur_col >= start_col && cur_col <= end_col) {
                    strcpy(chosen, raw);
                    break;
                }
                if (chosen[0] == '\0') strcpy(chosen, raw);
            }
        }
        scan = close + 1;
    }
    if (chosen[0] == '\0') return 0;

    char target[PATH_MAX];
    if (chosen[0] == '/') {
        snprintf(target, sizeof(target), "%s", chosen);
    } else {
        const char *bdir = (ent->base_dir && ent->base_dir[0]) ? ent->base_dir : ".";
        int n = snprintf(target, sizeof(target), "%s/%s", bdir, chosen);
        if (n < 0 || (size_t)n >= sizeof(target)) return 0;
    }
    char *canon_target = canonical_path_dup(target);
    const char *open_p = canon_target ? canon_target : target;
    struct stat st;
    if (stat(open_p, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(canon_target);
        return 0;
    }
    if (ent->orig_path && strcmp(ent->orig_path, open_p) != 0) {
        history_push(ent->orig_path);
    }
    view_from_file(open_p);
    free(canon_target);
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
                struct EditorSetPosition esp;
                memset(&esp, 0, sizeof(esp));
                esp.CurLine = 0;
                esp.CurPos = 0;
                esp.CurTabPos = -1;
                esp.TopScreenLine = 0;
                esp.LeftPos = 0;
                esp.Overtype = -1;
                g_info.EditorControl(ECTL_SETPOSITION, &esp);
            }
            free(fn);
        }
    }
    if (!ent) return 0;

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
                    int w = (ei.WindowSizeX > 48) ? ei.WindowSizeX - 7 : 72;
                    view_from_file_width(src, w);
                    free(src);
                    return 1;
                }
            }
        }
    }
    if (ke->wVirtualKeyCode == VK_BACK && !alt && !ctrl && !shift) {
        struct EditorInfo ei;
        memset(&ei, 0, sizeof(ei));
        if (g_info.EditorControl(ECTL_GETINFO, &ei) && find_by_id(ei.EditorID)) {
            char *prev = history_pop();
            if (prev) {
                view_from_file(prev);
                free(prev);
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
            if (ent && follow_local_md_link(ent, ei.CurLine, ei.CurPos)) {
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
    while (g_history_len > 0) free(g_history[--g_history_len]);
}
