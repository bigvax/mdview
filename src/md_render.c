#define _XOPEN_SOURCE 700
#include "md_render.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>

typedef struct Palette {
    uint8_t bg;
    uint8_t strong;
    uint8_t em;
    uint8_t link;
    uint8_t url;
    uint8_t strike;
    uint8_t dim;
    uint8_t task;
    uint8_t done;
    uint8_t code;
    uint8_t h1;
    uint8_t h2;
    uint8_t h3;
    uint8_t h4;
    uint8_t h2_bg;
    uint8_t th;
    uint8_t pipe;
    uint8_t frame;
    uint8_t alert[5];
    uint8_t comment;
} Palette;

static const Palette PALETTES[3] = {
    [MD_THEME_BLUE] = {
        .bg = 0x1, .strong = 0xF, .em = 0xE, .link = 0xA, .url = 0x3,
        .strike = 0x8, .dim = 0x7, .task = 0xE, .done = 0xA,
        .code = 0x0B, .h1 = 0x3F, .h2 = 0x1E, .h3 = 0x1F, .h4 = 0x1B,
        .h2_bg = 0x1, .th = 0x30, .pipe = 0x31, .frame = 0x13,
        .alert = { 0x1B, 0x1A, 0x1D, 0x1E, 0x1C }, .comment = 0x17,
    },
    [MD_THEME_BLACK] = {
        .bg = 0x0, .strong = 0xF, .em = 0xD, .link = 0xA, .url = 0x3,
        .strike = 0x8, .dim = 0x8, .task = 0xE, .done = 0x2,
        .code = 0x1E, .h1 = 0xB0, .h2 = 0x3F, .h3 = 0x0E, .h4 = 0x0F,
        .h2_bg = 0x3, .th = 0x1F, .pipe = 0x17, .frame = 0x08,
        .alert = { 0x0B, 0x0A, 0x0D, 0x0E, 0x0C }, .comment = 0x08,
    },
    [MD_THEME_WHITE] = {
        .bg = 0xF, .strong = 0x0, .em = 0x5, .link = 0x2, .url = 0x3,
        .strike = 0x7, .dim = 0x7, .task = 0x6, .done = 0x2,
        .code = 0x71, .h1 = 0x1F, .h2 = 0x3F, .h3 = 0xF1, .h4 = 0xF0,
        .h2_bg = 0x3, .th = 0x70, .pipe = 0x78, .frame = 0xF8,
        .alert = { 0xF1, 0xF2, 0xF5, 0xF6, 0xF4 }, .comment = 0xF7,
    },
};

typedef struct Labels {
    const char *image;
    const char *alert[5];
} Labels;

static const Labels LABELS[2] = {
    [MD_LANG_EN] = { "image", { "Note", "Tip", "Important", "Warning", "Caution" } },
    [MD_LANG_RU] = { "изображение", { "Примечание", "Совет", "Важно", "Предупреждение", "Осторожно" } },
};

MdLang md_detect_lang(void) {
    const char *env = getenv("MDPREVIEW_LANG");
    if (env && *env) {
        if (strcasecmp(env, "ru") == 0) return MD_LANG_RU;
        if (strcasecmp(env, "en") == 0) return MD_LANG_EN;
    }
    const char *loc = getenv("LC_ALL");
    if (!loc || !*loc) loc = getenv("LC_MESSAGES");
    if (!loc || !*loc) loc = getenv("LANG");
    if (loc) {
        if (strncasecmp(loc, "ru", 2) == 0) return MD_LANG_RU;
    }
    return MD_LANG_EN;
}

MdTheme md_detect_theme(void) {
    const char *env = getenv("MDPREVIEW_THEME");
    if (env && *env) {
        if (strcasecmp(env, "black") == 0) return MD_THEME_BLACK;
        if (strcasecmp(env, "white") == 0) return MD_THEME_WHITE;
    }
    return MD_THEME_BLUE;
}

typedef struct Buf {
    char *data;
    size_t len;
    size_t cap;
} Buf;

static int buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap * 2 : 128;
    while (ncap < b->len + extra + 1) ncap *= 2;
    char *p = realloc(b->data, ncap);
    if (!p) return -1;
    b->data = p;
    b->cap = ncap;
    return 0;
}

static int buf_put(Buf *b, const char *s, size_t n) {
    if (buf_reserve(b, n) != 0) return -1;
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return 0;
}

static int buf_puts(Buf *b, const char *s) {
    return buf_put(b, s, strlen(s));
}

static int buf_putc(Buf *b, char c) {
    return buf_put(b, &c, 1);
}

static int buf_put_rep(Buf *b, const char *s, int count) {
    size_t slen = strlen(s);
    for (int i = 0; i < count; i++) {
        if (buf_put(b, s, slen) != 0) return -1;
    }
    return 0;
}

static void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static size_t utf8_next(const char *s, size_t len, uint32_t *cp) {
    if (len == 0) {
        *cp = 0;
        return 0;
    }
    unsigned char b0 = (unsigned char)s[0];
    if (b0 < 0x80) {
        *cp = b0;
        return 1;
    }
    if ((b0 & 0xE0) == 0xC0 && len >= 2 && ((unsigned char)s[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        return 2;
    }
    if ((b0 & 0xF0) == 0xE0 && len >= 3 &&
        ((unsigned char)s[1] & 0xC0) == 0x80 && ((unsigned char)s[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
              (uint32_t)(s[2] & 0x3F);
        return 3;
    }
    if ((b0 & 0xF8) == 0xF0 && len >= 4 &&
        ((unsigned char)s[1] & 0xC0) == 0x80 && ((unsigned char)s[2] & 0xC0) == 0x80 &&
        ((unsigned char)s[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        return 4;
    }
    *cp = b0;
    return 1;
}

static int buf_put_utf8(Buf *b, uint32_t cp) {
    char tmp[4];
    size_t n = 0;
    if (cp < 0x80) {
        tmp[n++] = (char)cp;
    } else if (cp < 0x800) {
        tmp[n++] = (char)(0xC0 | (cp >> 6));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        tmp[n++] = (char)(0xE0 | (cp >> 12));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        tmp[n++] = (char)(0xF0 | (cp >> 18));
        tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    }
    return buf_put(b, tmp, n);
}

static int cp_width(uint32_t cp) {
    if (cp == 0xFE0F || cp == 0x200B || cp == 0x200D || (cp >= 0x300 && cp <= 0x36F)) {
        return 0;
    }
    int w = wcwidth((wchar_t)cp);
    return w < 0 ? 1 : w;
}

static int str_dwidth(const char *s, size_t len) {
    int w = 0;
    size_t i = 0;
    while (i < len) {
        uint32_t cp = 0;
        i += utf8_next(s + i, len - i, &cp);
        w += cp_width(cp);
    }
    return w;
}

static int str_chars(const char *s, size_t len) {
    int n = 0;
    size_t i = 0;
    while (i < len) {
        uint32_t cp = 0;
        i += utf8_next(s + i, len - i, &cp);
        n++;
    }
    return n;
}
enum {
    ST_PLAIN = 0,
    ST_STRONG,
    ST_EM,
    ST_CODE,
    ST_LINK,
    ST_URL,
    ST_STRIKE,
    ST_DIM,
    ST_TASK,
    ST_DONE,
    ST_RAW = 0x100
};

typedef struct StyledText {
    Buf text;
    uint16_t *styles;
    size_t ch_len;
    size_t ch_cap;
} StyledText;

static void st_free(StyledText *st) {
    buf_free(&st->text);
    free(st->styles);
    st->styles = NULL;
    st->ch_len = 0;
    st->ch_cap = 0;
}

static int st_append(StyledText *st, const char *s, size_t len, uint16_t style) {
    if (len == 0) return 0;
    int add = str_chars(s, len);
    if (st->ch_len + (size_t)add > st->ch_cap) {
        size_t ncap = st->ch_cap ? st->ch_cap * 2 : 64;
        while (ncap < st->ch_len + (size_t)add) ncap *= 2;
        uint16_t *p = realloc(st->styles, ncap * sizeof(*p));
        if (!p) return -1;
        st->styles = p;
        st->ch_cap = ncap;
    }
    if (buf_put(&st->text, s, len) != 0) return -1;
    for (int i = 0; i < add; i++) {
        st->styles[st->ch_len++] = style;
    }
    return 0;
}

static int st_append_cstr(StyledText *st, const char *s, uint16_t style) {
    return st_append(st, s, strlen(s), style);
}

static uint8_t resolve_attr(const Palette *pal, uint16_t style, int is_h1, int is_h2, int is_th) {
    if (style >= ST_RAW) return (uint8_t)(style & 0xFF);
    if (style == ST_CODE) return pal->code;
    if (is_h1) return pal->h1;
    uint8_t fg = 0xFF;
    switch (style) {
        case ST_STRONG: fg = pal->strong; break;
        case ST_EM:     fg = pal->em; break;
        case ST_LINK:   fg = pal->link; break;
        case ST_URL:    fg = pal->url; break;
        case ST_STRIKE: fg = pal->strike; break;
        case ST_DIM:    fg = pal->dim; break;
        case ST_TASK:   fg = pal->task; break;
        case ST_DONE:   fg = pal->done; break;
        default:        return 0;
    }
    uint8_t bg = pal->bg;
    if (is_h2) bg = pal->h2_bg;
    else if (is_th) bg = (uint8_t)(pal->th >> 4);
    return (uint8_t)((bg << 4) | fg);
}

static uint32_t rgb_pack3(const unsigned char c[3]) {
    return ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | (uint32_t)c[2];
}

static uint32_t g_key_fg[32];
static uint32_t g_key_bg[32];
static unsigned char g_key_has_fg[32];
static unsigned char g_key_has_bg[32];

enum {
    CK_NONE = 0,
    CK_H1, CK_H2, CK_H3, CK_H4, CK_H5, CK_H6,
    CK_STRONG, CK_EM, CK_LINK, CK_URL, CK_STRIKE, CK_DIM, CK_TASK, CK_DONE,
    CK_CODE, CK_TH, CK_PIPE, CK_FRAME, CK_BG,
    CK_CBODY, CK_CSTR, CK_CCMT, CK_CFLAG, CK_CKW, CK_CVAR, CK_COP
};

static int line_push_span_rgb(MdLine *ln, int start, int end, uint8_t attr,
                              uint32_t fg_rgb, uint32_t bg_rgb) {
    if (attr == 0 || start > end) return 0;
    if (ln->spans_len > 0) {
        MdSpan *prev = &ln->spans[ln->spans_len - 1];
        if (prev->attr == attr && prev->fg_rgb == fg_rgb &&
            prev->bg_rgb == bg_rgb && prev->end + 1 == start) {
            prev->end = end;
            return 0;
        }
    }
    if (ln->spans_len == ln->spans_cap) {
        size_t ncap = ln->spans_cap ? ln->spans_cap * 2 : 8;
        MdSpan *np = realloc(ln->spans, ncap * sizeof(*np));
        if (!np) return -1;
        ln->spans = np;
        ln->spans_cap = ncap;
    }
    ln->spans[ln->spans_len++] = (MdSpan){ start, end, attr, fg_rgb, bg_rgb };
    return 0;
}

static int line_push_span(MdLine *ln, int start, int end, uint8_t attr) {
    uint32_t fg = rgb_pack3(g_md_fg_rgb[attr & 0x0F]);
    uint32_t bg = rgb_pack3(g_md_bg_rgb[(attr >> 4) & 0x0F]);
    return line_push_span_rgb(ln, start, end, attr, fg, bg);
}

static int style_to_ck(uint16_t style) {
    switch (style) {
        case ST_STRONG: return CK_STRONG;
        case ST_EM:     return CK_EM;
        case ST_LINK:   return CK_LINK;
        case ST_URL:    return CK_URL;
        case ST_STRIKE: return CK_STRIKE;
        case ST_DIM:    return CK_DIM;
        case ST_TASK:   return CK_TASK;
        case ST_DONE:   return CK_DONE;
        case ST_CODE:   return CK_CODE;
        default:        return CK_NONE;
    }
}

static MdLine *doc_add_line(MdDoc *doc, const char *utf8, size_t len) {
    if (doc->lines_len == doc->lines_cap) {
        size_t ncap = doc->lines_cap ? doc->lines_cap * 2 : 64;
        MdLine *p = realloc(doc->lines, ncap * sizeof(*p));
        if (!p) return NULL;
        doc->lines = p;
        doc->lines_cap = ncap;
    }
    char *copy = malloc(len + 1);
    if (!copy) return NULL;
    if (len > 0) memcpy(copy, utf8, len);
    copy[len] = '\0';
    MdLine *ln = &doc->lines[doc->lines_len++];
    memset(ln, 0, sizeof(*ln));
    ln->utf8 = copy;
    return ln;
}

static int g_cur_head_ck = CK_NONE;

static int doc_add_styled(MdDoc *doc, const StyledText *st, const Palette *pal,
                          uint8_t base_attr, int is_h1, int is_h2, int is_th) {
    const char *txt = st->text.data ? st->text.data : "";
    MdLine *ln = doc_add_line(doc, txt, st->text.len);
    if (!ln) return -1;
    uint32_t def_bg = g_key_has_bg[CK_BG]
                          ? g_key_bg[CK_BG]
                          : rgb_pack3(g_md_bg_rgb[pal->bg & 0x0F]);
    uint32_t base_fg = rgb_pack3(g_md_fg_rgb[base_attr & 0x0F]);
    uint32_t base_bg = base_attr ? rgb_pack3(g_md_bg_rgb[(base_attr >> 4) & 0x0F]) : def_bg;
    if (g_cur_head_ck >= CK_H1 && g_cur_head_ck <= CK_H6) {
        if (g_key_has_fg[g_cur_head_ck]) base_fg = g_key_fg[g_cur_head_ck];
        if (g_key_has_bg[g_cur_head_ck]) base_bg = g_key_bg[g_cur_head_ck];
    } else if (is_th) {
        if (g_key_has_fg[CK_TH]) base_fg = g_key_fg[CK_TH];
        if (g_key_has_bg[CK_TH]) base_bg = g_key_bg[CK_TH];
    }
    for (size_t i = 0; i < st->ch_len; i++) {
        uint16_t raw_st = st->styles[i];
        uint8_t a = resolve_attr(pal, raw_st, is_h1, is_h2, is_th);
        if (a == 0) a = base_attr;
        if (a == 0) continue;
        uint32_t fg = rgb_pack3(g_md_fg_rgb[a & 0x0F]);
        uint32_t bg = rgb_pack3(g_md_bg_rgb[(a >> 4) & 0x0F]);
        int ck = style_to_ck(raw_st);
        if (ck == CK_NONE && base_attr != 0 && raw_st == ST_PLAIN) {
            fg = base_fg;
            bg = base_bg;
        } else if (ck != CK_NONE) {
            if (g_key_has_fg[ck]) fg = g_key_fg[ck];
            if (ck == CK_CODE && g_key_has_bg[CK_CODE]) bg = g_key_bg[CK_CODE];
            else if (g_cur_head_ck >= CK_H1 && g_cur_head_ck <= CK_H6) bg = base_bg;
            else if (is_th) bg = base_bg;
        } else if (raw_st >= ST_RAW) {
            if (g_key_has_fg[CK_FRAME] && a == pal->frame) fg = g_key_fg[CK_FRAME];
            if (g_key_has_bg[CK_FRAME] && a == pal->frame) bg = g_key_bg[CK_FRAME];
        }
        if (g_cur_head_ck >= CK_H1 && g_cur_head_ck <= CK_H6 && raw_st != ST_CODE) {
            a = (uint8_t)((base_attr & 0xF0) | (a & 0x0F));
            bg = base_bg;
        }
        if (line_push_span_rgb(ln, (int)i, (int)i, a, fg, bg) != 0) return -1;
    }
    return 0;
}
typedef struct Entity {
    const char *name;
    uint32_t cp;
} Entity;

static const Entity ENTITIES[] = {
    { "amp", 38 }, { "lt", 60 }, { "gt", 62 }, { "quot", 34 }, { "apos", 39 },
    { "nbsp", 160 }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "hellip", 0x2026 },
    { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "times", 0xD7 },
    { "rarr", 0x2192 }, { "larr", 0x2190 }, { "laquo", 0xAB }, { "raquo", 0xBB },
    { "bull", 0x2022 }, { "middot", 0xB7 }, { "deg", 0xB0 }, { "plusmn", 0xB1 },
    { "check", 0x2713 }, { "euro", 0x20AC },
};

static int decode_entity(const char *s, size_t len, uint32_t *cp, size_t *consumed) {
    if (len < 3 || s[0] != '&') return 0;
    size_t semi = 1;
    while (semi < len && semi < 12 && s[semi] != ';') semi++;
    if (semi >= len || s[semi] != ';') return 0;
    if (s[1] == '#') {
        char *endp = NULL;
        unsigned long v = (s[2] == 'x' || s[2] == 'X')
                              ? strtoul(s + 3, &endp, 16)
                              : strtoul(s + 2, &endp, 10);
        if (endp == s + semi && v <= 0x10FFFF) {
            *cp = (uint32_t)v;
            *consumed = semi + 1;
            return 1;
        }
        return 0;
    }
    size_t nlen = semi - 1;
    for (size_t i = 0; i < sizeof(ENTITIES) / sizeof(ENTITIES[0]); i++) {
        if (strlen(ENTITIES[i].name) == nlen && memcmp(s + 1, ENTITIES[i].name, nlen) == 0) {
            *cp = ENTITIES[i].cp;
            *consumed = semi + 1;
            return 1;
        }
    }
    return 0;
}

static int html_attr_val(const char *tag, size_t tag_len, const char *attr,
                         const char **val_out, size_t *len_out) {
    size_t alen = strlen(attr);
    size_t i = 0;
    while (i + alen < tag_len) {
        if (isspace((unsigned char)tag[i])) {
            while (i < tag_len && isspace((unsigned char)tag[i])) i++;
            if (i + alen <= tag_len && strncasecmp(tag + i, attr, alen) == 0) {
                size_t j = i + alen;
                while (j < tag_len && isspace((unsigned char)tag[j])) j++;
                if (j < tag_len && tag[j] == '=') {
                    j++;
                    while (j < tag_len && isspace((unsigned char)tag[j])) j++;
                    if (j < tag_len && (tag[j] == '"' || tag[j] == '\'')) {
                        char q = tag[j++];
                        size_t start = j;
                        while (j < tag_len && tag[j] != q) j++;
                        if (j < tag_len) {
                            *val_out = tag + start;
                            *len_out = j - start;
                            return 1;
                        }
                    } else {
                        size_t start = j;
                        while (j < tag_len && !isspace((unsigned char)tag[j]) &&
                               tag[j] != '>' && tag[j] != '/') {
                            j++;
                        }
                        if (j > start) {
                            *val_out = tag + start;
                            *len_out = j - start;
                            return 1;
                        }
                    }
                }
            }
        }
        i++;
    }
    return 0;
}

typedef struct RefLink {
    char *key;
    char *url;
} RefLink;

static RefLink *g_refs = NULL;
static size_t g_refs_len = 0;

static void refs_clear(void) {
    for (size_t i = 0; i < g_refs_len; i++) {
        free(g_refs[i].key);
        free(g_refs[i].url);
    }
    free(g_refs);
    g_refs = NULL;
    g_refs_len = 0;
}

static int parse_ref_def(const char *line, const char **k_out, size_t *klen_out,
                         const char **u_out, size_t *ulen_out) {
    const char *p = line;
    while (*p == ' ') p++;
    if (*p != '[' || p[1] == '^') return 0;
    const char *close = strchr(p + 1, ']');
    if (!close || close == p + 1 || close[1] != ':') return 0;
    const char *u = close + 2;
    while (*u == ' ' || *u == 0x09) u++;
    if (*u == '<') {
        u++;
        const char *gt = strchr(u, '>');
        if (!gt || gt == u) return 0;
        *k_out = p + 1;
        *klen_out = (size_t)(close - (p + 1));
        *u_out = u;
        *ulen_out = (size_t)(gt - u);
        return 1;
    }
    const char *ue = u;
    while (*ue && !isspace((unsigned char)*ue)) ue++;
    if (ue == u) return 0;
    *k_out = p + 1;
    *klen_out = (size_t)(close - (p + 1));
    *u_out = u;
    *ulen_out = (size_t)(ue - u);
    return 1;
}

static int fence_len(const char *s, char *out_ch);

typedef struct { char *key; char *text; int num; } FootnoteItem;
static FootnoteItem *g_notes = NULL;
static size_t g_notes_len = 0;
static int g_notes_next = 1;

static void footnotes_clear(void) {
    for (size_t i = 0; i < g_notes_len; i++) {
        free(g_notes[i].key);
        free(g_notes[i].text);
    }
    free(g_notes);
    g_notes = NULL; g_notes_len = 0; g_notes_next = 1;
}

static int parse_footnote_def(const char *line, const char **k_out, size_t *kl_out, const char **t_out) {
    const char *q = line;
    while (*q == ' ') q++;
    if (q[0] != '[' || q[1] != '^') return 0;
    const char *cl = strchr(q + 2, ']');
    if (!cl || cl == q + 2 || cl[1] != ':') return 0;
    const char *tx = cl + 2;
    while (*tx == ' ' || *tx == 0x09) tx++;
    *k_out = q + 2; *kl_out = (size_t)(cl - (q + 2)); *t_out = tx;
    return 1;
}

static void footnotes_collect(const char *const *lines, size_t cnt) {
    footnotes_clear();
    char fch = 0;
    int inf = 0;
    for (size_t i = 0; i < cnt; i++) {
        char ech = 0;
        int fl = fence_len(lines[i], &ech);
        if (fl > 0) {
            if (!inf) { inf = fl; fch = ech; }
            else if (fl >= inf && ech == fch) inf = 0;
            continue;
        }
        if (inf) continue;
        const char *k = NULL, *tx = NULL;
        size_t kl = 0;
        if (parse_footnote_def(lines[i], &k, &kl, &tx)) {
            FootnoteItem *np = realloc(g_notes, (g_notes_len + 1) * sizeof(*np));
            if (!np) return;
            g_notes = np;
            g_notes[g_notes_len].key = strndup(k, kl);
            g_notes[g_notes_len].text = strdup(tx);
            g_notes[g_notes_len].num = 0;
            if (g_notes[g_notes_len].key && g_notes[g_notes_len].text) g_notes_len++;
            else { free(g_notes[g_notes_len].key); free(g_notes[g_notes_len].text); }
        }
    }
}

static int footnotes_use(const char *k, size_t kl) {
    for (size_t i = 0; i < g_notes_len; i++) {
        if (strlen(g_notes[i].key) == kl && strncasecmp(g_notes[i].key, k, kl) == 0) {
            if (g_notes[i].num == 0) g_notes[i].num = g_notes_next++;
            return g_notes[i].num;
        }
    }
    return 0;
}

static int parse_quote_prefix(const char *line, int *depth_out, const char **rest_out) {
    const char *q = line;
    int d = 0;
    for (;;) {
        const char *t = q;
        while (*t == ' ') t++;
        if (*t != '>') break;
        d++; q = t + 1;
        if (*q == ' ') q++;
    }
    if (!d) return 0;
    *depth_out = d; *rest_out = q;
    return 1;
}

static int detect_alert_kind(const char *txt, const char **rest_out) {
    static const char *const TAGS[5] = { "[!NOTE]", "[!TIP]", "[!IMPORTANT]", "[!WARNING]", "[!CAUTION]" };
    const char *t = txt;
    while (*t == ' ') t++;
    for (int k = 0; k < 5; k++) {
        size_t tl = strlen(TAGS[k]);
        if (strncasecmp(t, TAGS[k], tl) == 0 && (t[tl] == 0 || isspace((unsigned char)t[tl]))) {
            const char *r = t + tl;
            while (*r == ' ' || *r == 0x09) r++;
            *rest_out = r;
            return k + 1;
        }
    }
    return 0;
}

static void refs_collect(const char *const *src_lines, size_t src_count) {
    refs_clear();
    char fch = 0;
    int in_fence = 0;
    for (size_t i = 0; i < src_count; i++) {
        char ech = 0;
        int fl = fence_len(src_lines[i], &ech);
        if (fl > 0) {
            if (!in_fence) { in_fence = fl; fch = ech; }
            else if (fl >= in_fence && ech == fch) { in_fence = 0; }
            continue;
        }
        if (in_fence) continue;
        const char *k = NULL, *u = NULL;
        size_t kl = 0, ul = 0;
        if (parse_ref_def(src_lines[i], &k, &kl, &u, &ul)) {
            RefLink *np = realloc(g_refs, (g_refs_len + 1) * sizeof(*np));
            if (!np) return;
            g_refs = np;
            g_refs[g_refs_len].key = strndup(k, kl);
            g_refs[g_refs_len].url = strndup(u, ul);
            if (g_refs[g_refs_len].key && g_refs[g_refs_len].url) {
                g_refs_len++;
            } else {
                free(g_refs[g_refs_len].key);
                free(g_refs[g_refs_len].url);
            }
        }
    }
}

static const char *refs_lookup(const char *k, size_t klen) {
    for (size_t i = 0; i < g_refs_len; i++) {
        if (strlen(g_refs[i].key) == klen &&
            strncasecmp(g_refs[i].key, k, klen) == 0) {
            return g_refs[i].url;
        }
    }
    return NULL;
}

static int parse_ordered_marker(const char *p, size_t *mlen_out) {
    size_t d = 0;
    while (isdigit((unsigned char)p[d]) && d < 6) d++;
    if (d == 0) return 0;
    if ((p[d] == '.' || p[d] == ')') && p[d + 1] == ' ') {
        *mlen_out = d + 2;
        return 1;
    }
    return 0;
}

static void parse_inline(const char *s, size_t len, uint16_t cur_style,
                         const Labels *lbl, StyledText *out) {
    size_t i = 0;
    while (i < len) {
        char c = s[i];
        if (c == '\\' && i + 1 < len && ispunct((unsigned char)s[i + 1])) {
            st_append(out, s + i + 1, 1, cur_style);
            i += 2;
            continue;
        }
        if (c == '`') {
            size_t ticks = 1;
            while (i + ticks < len && s[i + ticks] == '`') ticks++;
            size_t j = i + ticks;
            int found = 0;
            while (j + ticks <= len) {
                if (memcmp(s + j, s + i, ticks) == 0 &&
                    (j + ticks == len || s[j + ticks] != '`')) {
                    found = 1;
                    break;
                }
                j++;
            }
            if (found) {
                const char *cs = s + i + ticks;
                size_t clen = j - (i + ticks);
                if (clen >= 2 && cs[0] == ' ' && cs[clen - 1] == ' ') {
                    cs++;
                    clen -= 2;
                }
                st_append(out, cs, clen, ST_CODE);
                i = j + ticks;
                continue;
            }
            st_append(out, s + i, ticks, cur_style);
            i += ticks;
            continue;
        }
        if (c == '*' || c == '_') {
            size_t run = 1;
            while (i + run < len && s[i + run] == c) run++;
            size_t d = run >= 2 ? 2 : 1;
            if (i + d < len && !isspace((unsigned char)s[i + d])) {
                size_t j = i + d;
                int found = 0;
                while (j + d <= len) {
                    if (s[j] == c && (d == 1 || s[j + 1] == c) &&
                        !isspace((unsigned char)s[j - 1])) {
                        found = 1;
                        break;
                    }
                    j++;
                }
                if (found) {
                    uint16_t inner = (d == 2) ? ST_STRONG : ST_EM;
                    parse_inline(s + i + d, j - (i + d), inner, lbl, out);
                    i = j + d;
                    continue;
                }
            }
            st_append(out, s + i, run, cur_style);
            i += run;
            continue;
        }
        if (c == '~' && i + 1 < len && s[i + 1] == '~') {
            size_t j = i + 2;
            int found = 0;
            while (j + 2 <= len) {
                if (s[j] == '~' && s[j + 1] == '~') {
                    found = 1;
                    break;
                }
                j++;
            }
            if (found && j > i + 2) {
                parse_inline(s + i + 2, j - (i + 2), ST_STRIKE, lbl, out);
                i = j + 2;
                continue;
            }
        }
        if (c == '[' || (c == '!' && i + 1 < len && s[i + 1] == '[')) {
            int is_img = (c == '!');
            size_t o = is_img ? i + 1 : i;
            size_t close = o + 1;
            int depth = 1;
            while (close < len && depth > 0) {
                if (s[close] == '[') depth++;
                else if (s[close] == ']') depth--;
                if (depth > 0) close++;
            }
            if (depth == 0 && !is_img && close + 1 < len && s[close + 1] == '[') {
                size_t rc = close + 2;
                while (rc < len && s[rc] != ']') rc++;
                if (rc < len) {
                    const char *t = s + o + 1;
                    size_t tlen = close - (o + 1);
                    const char *rk = (rc > close + 2) ? (s + close + 2) : t;
                    size_t rkl = (rc > close + 2) ? (rc - (close + 2)) : tlen;
                    const char *url = refs_lookup(rk, rkl);
                    if (url) {
                        parse_inline(t, tlen, ST_LINK, lbl, out);
                        if (*url) {
                            st_append_cstr(out, " (", ST_URL);
                            st_append_cstr(out, url, ST_URL);
                            st_append_cstr(out, ")", ST_URL);
                        }
                        i = rc + 1;
                        continue;
                    }
                }
            }
            if (depth == 0 && !is_img) {
                const char *t = s + o + 1;
                size_t tlen = close - (o + 1);
                const char *url = refs_lookup(t, tlen);
                if (url && (close + 1 == len || s[close + 1] != '(')) {
                    parse_inline(t, tlen, ST_LINK, lbl, out);
                    if (*url && url[0] != '#') {
                        st_append_cstr(out, " (", ST_URL);
                        st_append_cstr(out, url, ST_URL);
                        st_append_cstr(out, ")", ST_URL);
                    }
                    i = close + 1;
                    continue;
                }
            }
            if (depth == 0 && close + 1 < len && s[close + 1] == '(') {
                size_t pe = close + 2;
                int pdepth = 1;
                while (pe < len && pdepth > 0) {
                    if (s[pe] == '(') pdepth++;
                    else if (s[pe] == ')') pdepth--;
                    if (pdepth > 0) pe++;
                }
                if (pdepth == 0) {
                    const char *t = s + o + 1;
                    size_t tlen = close - (o + 1);
                    const char *u = s + close + 2;
                    size_t ulen = pe - (close + 2);
                    while (ulen > 0 && isspace((unsigned char)*u)) { u++; ulen--; }
                    while (ulen > 0 && isspace((unsigned char)u[ulen - 1])) ulen--;
                    if (is_img) {
                        st_append_cstr(out, "[", ST_DIM);
                        st_append_cstr(out, lbl->image, ST_DIM);
                        st_append_cstr(out, ": ", ST_DIM);
                        if (tlen > 0) parse_inline(t, tlen, ST_DIM, lbl, out);
                        else st_append(out, u, ulen, ST_DIM);
                        st_append_cstr(out, "]", ST_DIM);
                    } else {
                        parse_inline(t, tlen, ST_LINK, lbl, out);
                        if (ulen > 0 && u[0] != '#' &&
                            !(ulen == tlen && memcmp(u, t, ulen) == 0)) {
                            st_append_cstr(out, " (", ST_URL);
                            st_append(out, u, ulen, ST_URL);
                            st_append_cstr(out, ")", ST_URL);
                        }
                    }
                    i = pe + 1;
                    continue;
                }
            }
        }
        /* autolink_added */
        if (c == '<' && (strncasecmp(s + i + 1, "https://", 8) == 0 ||
                         strncasecmp(s + i + 1, "http://", 7) == 0 ||
                         strncasecmp(s + i + 1, "mailto:", 7) == 0)) {
            size_t gt = i + 1;
            while (gt < len && s[gt] != '>' && !isspace((unsigned char)s[gt])) gt++;
            if (gt < len && s[gt] == '>') {
                const char *u = s + i + 1;
                size_t ul = gt - (i + 1);
                if (strncasecmp(u, "mailto:", 7) == 0) {
                    u += 7;
                    ul -= 7;
                }
                st_append(out, u, ul, ST_LINK);
                i = gt + 1;
                continue;
            }
        }
        if (c == '<' && i + 4 < len && strncasecmp(s + i, "<img", 4) == 0 &&
            (isspace((unsigned char)s[i + 4]) || s[i + 4] == '/' || s[i + 4] == '>')) {
            size_t j = i + 4;
            char q = 0;
            while (j < len) {
                if (q) {
                    if (s[j] == q) q = 0;
                } else if (s[j] == '"' || s[j] == '\'') {
                    q = s[j];
                } else if (s[j] == '>') {
                    break;
                }
                j++;
            }
            if (j < len && s[j] == '>') {
                const char *tag = s + i;
                size_t tlen = j - i + 1;
                const char *alt = NULL, *src_attr = NULL;
                size_t alt_len = 0, src_len = 0;
                html_attr_val(tag, tlen, "alt", &alt, &alt_len);
                html_attr_val(tag, tlen, "src", &src_attr, &src_len);
                st_append_cstr(out, "[", ST_DIM);
                st_append_cstr(out, lbl->image, ST_DIM);
                if (alt && alt_len > 0) {
                    st_append_cstr(out, ": ", ST_DIM);
                    parse_inline(alt, alt_len, ST_DIM, lbl, out);
                } else if (src_attr && src_len > 0) {
                    st_append_cstr(out, ": ", ST_DIM);
                    st_append(out, src_attr, src_len, ST_DIM);
                }
                st_append_cstr(out, "]", ST_DIM);
                i = j + 1;
                continue;
            }
        }
        if (c == '[' && i + 2 < len && s[i + 1] == '^') {
            size_t cl = i + 2;
            while (cl < len && s[cl] != ']' && !isspace((unsigned char)s[cl])) cl++;
            if (cl < len && cl > i + 2 && s[cl] == ']') {
                int num = footnotes_use(s + i + 2, cl - (i + 2));
                if (num > 0) {
                    char tag[24];
                    snprintf(tag, sizeof(tag), "[%d]", num);
                    st_append_cstr(out, tag, ST_TASK);
                    i = cl + 1; continue;
                }
            }
        }
        if (c == '&') {
            uint32_t cp = 0;
            size_t cons = 0;
            if (decode_entity(s + i, len - i, &cp, &cons)) {
                Buf eb = { 0 };
                if (buf_put_utf8(&eb, cp) == 0 && eb.data) {
                    st_append(out, eb.data, eb.len, cur_style);
                }
                buf_free(&eb);
                i += cons;
                continue;
            }
        }
        uint32_t cp = 0;
        size_t step = utf8_next(s + i, len - i, &cp);
        st_append(out, s + i, step, cur_style);
        i += step;
    }
}
static void emit_wrapped_styled(MdDoc *doc, const StyledText *src, int width,
                                const char *first_pref, const char *cont_pref,
                                uint16_t pref_style, const Palette *pal,
                                uint8_t base_attr, int is_h1, int is_h2, int is_th) {
    if (width < 12) width = 12;
    const char *txt = src->text.data ? src->text.data : "";
    size_t blen = src->text.len;
    int first_w = str_dwidth(first_pref, strlen(first_pref));
    int cont_w = str_dwidth(cont_pref, strlen(cont_pref));
    int line_idx = 0;
    size_t bpos = 0, cpos = 0;

    do {
        const char *pref = (line_idx == 0) ? first_pref : cont_pref;
        int avail = width - ((line_idx == 0) ? first_w : cont_w);
        if (avail < 4) avail = 4;

        StyledText line = { 0 };
        st_append_cstr(&line, pref, pref_style);

        int acc = 0;
        size_t last_sp_b = 0, last_sp_c = 0, last_sp_out_b = 0, last_sp_out_c = 0;
        int has_sp = 0;
        size_t start_b = bpos;

        while (bpos < blen) {
            uint32_t cp = 0;
            size_t step = utf8_next(txt + bpos, blen - bpos, &cp);
            int cw = cp_width(cp);
            if (acc + cw > avail && bpos > start_b) {
                if (has_sp) {
                    line.text.len = last_sp_out_b;
                    line.text.data[line.text.len] = '\0';
                    line.ch_len = last_sp_out_c;
                    bpos = last_sp_b;
                    cpos = last_sp_c;
                }
                break;
            }
            if (cp == ' ') {
                has_sp = 1;
                last_sp_out_b = line.text.len;
                last_sp_out_c = line.ch_len;
                last_sp_b = bpos + step;
                last_sp_c = cpos + 1;
            }
            uint16_t st = (cpos < src->ch_len) ? src->styles[cpos] : ST_PLAIN;
            st_append(&line, txt + bpos, step, st);
            acc += cw;
            bpos += step;
            cpos++;
        }

        if (is_h1 || is_h2 || base_attr != 0) {
            int cur_w = str_dwidth(line.text.data ? line.text.data : "", line.text.len);
            while (cur_w < width) {
                st_append_cstr(&line, " ", ST_PLAIN);
                cur_w++;
            }
        }
        doc_add_styled(doc, &line, pal, base_attr, is_h1, is_h2, is_th);
        st_free(&line);
        line_idx++;
    } while (bpos < blen);
}

static int is_blank_line(const char *s) {
    while (*s) {
        if (!isspace((unsigned char)*s)) return 0;
        s++;
    }
    return 1;
}

static int is_hr_line(const char *s) {
    while (*s == ' ') s++;
    char ch = *s;
    if (ch != '-' && ch != '*' && ch != '_') return 0;
    int cnt = 0;
    while (*s) {
        if (*s == ch) cnt++;
        else if (!isspace((unsigned char)*s)) return 0;
        s++;
    }
    return cnt >= 3;
}

static int fence_len(const char *s, char *out_ch) {
    while (*s == ' ') s++;
    if (*s != '`' && *s != '~') return 0;
    char ch = *s;
    int n = 0;
    while (s[n] == ch) n++;
    if (n < 3) return 0;
    *out_ch = ch;
    return n;
}

static int is_delim_row(const char *s) {
    int dashes = 0;
    while (*s) {
        if (*s == '-') dashes++;
        else if (*s != '|' && *s != ':' && !isspace((unsigned char)*s)) return 0;
        s++;
    }
    return dashes >= 1;
}

static void split_table_cells(const char *line, char ***cells_out, size_t *count_out) {
    while (isspace((unsigned char)*line)) line++;
    if (*line == '|') line++;
    size_t len = strlen(line);
    while (len > 0 && isspace((unsigned char)line[len - 1])) len--;
    if (len > 0 && line[len - 1] == '|' && (len < 2 || line[len - 2] != '\\')) len--;

    char **cells = NULL;
    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || (line[i] == '|' && (i == 0 || line[i - 1] != '\\'))) {
            size_t a = start, b = i;
            while (a < b && isspace((unsigned char)line[a])) a++;
            while (b > a && isspace((unsigned char)line[b - 1])) b--;
            char *cell = malloc(b - a + 1);
            if (cell) {
                memcpy(cell, line + a, b - a);
                cell[b - a] = '\0';
                char **np = realloc(cells, (count + 1) * sizeof(*np));
                if (np) {
                    cells = np;
                    cells[count++] = cell;
                } else {
                    free(cell);
                }
            }
            start = i + 1;
        }
    }
    *cells_out = cells;
    *count_out = count;
}

static void emit_table_border(MdDoc *doc, const int *w, size_t ncol,
                              const char *l, const char *fill,
                              const char *mid, const char *r, uint8_t frame_attr) {
    Buf b = { 0 };
    buf_puts(&b, l);
    for (size_t c = 0; c < ncol; c++) {
        buf_put_rep(&b, fill, w[c] + 2);
        buf_puts(&b, (c + 1 < ncol) ? mid : r);
    }
    MdLine *ln = doc_add_line(doc, b.data ? b.data : "", b.len);
    if (ln && ln->utf8) {
        int chars = str_chars(ln->utf8, b.len);
        if (chars > 0) line_push_span(ln, 0, chars - 1, frame_attr);
    }
    buf_free(&b);
}
static void render_table(MdDoc *doc, const char *const *src, size_t first, size_t last,
                         int width, const Labels *lbl, const Palette *pal) {
    int has_hdr = (first < last && is_delim_row(src[first + 1]));
    size_t max_rows = last - first + 1;
    char ***rows = calloc(max_rows, sizeof(*rows));
    size_t *rcounts = calloc(max_rows, sizeof(*rcounts));
    if (!rows || !rcounts) {
        free(rows);
        free(rcounts);
        return;
    }
    size_t nrows = 0, ncol = 0;
    for (size_t i = first; i <= last; i++) {
        if (has_hdr && i == first + 1) continue;
        split_table_cells(src[i], &rows[nrows], &rcounts[nrows]);
        if (rcounts[nrows] > ncol) ncol = rcounts[nrows];
        nrows++;
    }
    if (ncol > 0) {
        int *colw = calloc(ncol, sizeof(*colw));
        for (size_t c = 0; c < ncol; c++) colw[c] = 3;
        for (size_t r = 0; r < nrows; r++) {
            for (size_t c = 0; c < rcounts[r]; c++) {
                StyledText st = { 0 };
                parse_inline(rows[r][c], strlen(rows[r][c]), ST_PLAIN, lbl, &st);
                int dw = str_dwidth(st.text.data ? st.text.data : "", st.text.len);
                if (dw > colw[c]) colw[c] = dw;
                st_free(&st);
            }
        }
        int avail = width - (int)(3 * ncol + 1);
        int sum = 0;
        for (size_t c = 0; c < ncol; c++) sum += colw[c];
        while (sum > avail && avail > (int)(4 * ncol)) {
            size_t widest = 0;
            for (size_t c = 1; c < ncol; c++) {
                if (colw[c] > colw[widest]) widest = c;
            }
            if (colw[widest] <= 4) break;
            colw[widest]--;
            sum--;
        }

        emit_table_border(doc, colw, ncol,
                          has_hdr ? "╒" : "┌", has_hdr ? "═" : "─",
                          has_hdr ? "╤" : "┬", has_hdr ? "╕" : "┐", pal->frame);
        for (size_t r = 0; r < nrows; r++) {
            int is_th = (has_hdr && r == 0);
            uint16_t sep_st = (uint16_t)(ST_RAW | pal->frame);
            StyledText line = { 0 };
            st_append_cstr(&line, "│ ", sep_st);
            for (size_t c = 0; c < ncol; c++) {
                StyledText cell = { 0 };
                if (c < rcounts[r]) {
                    parse_inline(rows[r][c], strlen(rows[r][c]), ST_PLAIN, lbl, &cell);
                }
                int used = 0;
                const char *ct = cell.text.data ? cell.text.data : "";
                size_t bp = 0, cp_idx = 0;
                while (bp < cell.text.len) {
                    uint32_t cp = 0;
                    size_t step = utf8_next(ct + bp, cell.text.len - bp, &cp);
                    int cw = cp_width(cp);
                    if (used + cw > colw[c]) break;
                    uint16_t s = (cp_idx < cell.ch_len) ? cell.styles[cp_idx] : ST_PLAIN;
                    st_append(&line, ct + bp, step, s);
                    used += cw;
                    bp += step;
                    cp_idx++;
                }
                while (used < colw[c]) {
                    st_append_cstr(&line, " ", ST_PLAIN);
                    used++;
                }
                st_append_cstr(&line, (c + 1 < ncol) ? " │ " : " │", sep_st);
                st_free(&cell);
            }
            doc_add_styled(doc, &line, pal, is_th ? pal->th : 0, 0, 0, is_th);
            st_free(&line);
            if (is_th) {
                emit_table_border(doc, colw, ncol, "╞", "═", "╪", "╡", pal->frame);
            }
        }
        emit_table_border(doc, colw, ncol, "└", "─", "┴", "┘", pal->frame);
        free(colw);
    }

    for (size_t r = 0; r < nrows; r++) {
        for (size_t c = 0; c < rcounts[r]; c++) free(rows[r][c]);
        free(rows[r]);
    }
    free(rows);
    free(rcounts);
}
enum {
    CODE_LANG_OTHER = 0,
    CODE_LANG_SHELL,
    CODE_LANG_PHP,
    CODE_LANG_JSON,
    CODE_LANG_JS,
    CODE_LANG_PY,
    CODE_LANG_C,
    CODE_LANG_SQL,
    CODE_LANG_INI,
    CODE_LANG_DIFF,
    CODE_LANG_XML
};

static uint8_t g_code_body = 0x0B;
static uint8_t g_code_str  = 0x0A;
static uint8_t g_code_cmt  = 0x03;
static uint8_t g_code_flag = 0x0E;
static uint8_t g_code_kw   = 0x0F;
static uint8_t g_code_var  = 0x0D;
static uint8_t g_code_op   = 0x0C;

static int detect_fence_lang(const char *s, size_t len) {
    while (len > 0 && isspace((unsigned char)*s)) { s++; len--; }
    size_t w = 0;
    while (w < len && !isspace((unsigned char)s[w])) w++;
    if (w == 0) return CODE_LANG_OTHER;
    if ((w == 4 && strncasecmp(s, "bash", 4) == 0) ||
        (w == 2 && strncasecmp(s, "sh", 2) == 0) ||
        (w == 3 && strncasecmp(s, "zsh", 3) == 0) ||
        (w == 5 && strncasecmp(s, "shell", 5) == 0) ||
        (w == 10 && strncasecmp(s, "powershell", 10) == 0) ||
        (w == 4 && strncasecmp(s, "pwsh", 4) == 0)) return CODE_LANG_SHELL;
    if (w == 3 && strncasecmp(s, "php", 3) == 0) return CODE_LANG_PHP;
    if ((w == 4 && strncasecmp(s, "json", 4) == 0) ||
        (w == 5 && strncasecmp(s, "jsonc", 5) == 0)) return CODE_LANG_JSON;
    if ((w == 2 && strncasecmp(s, "js", 2) == 0) ||
        (w == 10 && strncasecmp(s, "javascript", 10) == 0) ||
        (w == 2 && strncasecmp(s, "ts", 2) == 0) ||
        (w == 10 && strncasecmp(s, "typescript", 10) == 0)) return CODE_LANG_JS;
    if ((w == 6 && strncasecmp(s, "python", 6) == 0) ||
        (w == 2 && strncasecmp(s, "py", 2) == 0)) return CODE_LANG_PY;
    if ((w == 1 && strncasecmp(s, "c", 1) == 0) ||
        (w == 1 && strncasecmp(s, "h", 1) == 0) ||
        (w == 3 && strncasecmp(s, "cpp", 3) == 0) ||
        (w == 3 && strncasecmp(s, "hpp", 3) == 0) ||
        (w == 2 && strncasecmp(s, "cc", 2) == 0) ||
        (w == 3 && strncasecmp(s, "cxx", 3) == 0)) return CODE_LANG_C;
    if (w == 3 && strncasecmp(s, "sql", 3) == 0) return CODE_LANG_SQL;
    if ((w == 4 && strncasecmp(s, "diff", 4) == 0) ||
        (w == 5 && strncasecmp(s, "patch", 5) == 0)) return CODE_LANG_DIFF;
    if ((w == 3 && strncasecmp(s, "xml", 3) == 0) ||
        (w == 4 && strncasecmp(s, "html", 4) == 0) ||
        (w == 3 && strncasecmp(s, "svg", 3) == 0)) return CODE_LANG_XML;
    if ((w == 3 && strncasecmp(s, "ini", 3) == 0) ||
        (w == 4 && strncasecmp(s, "conf", 4) == 0) ||
        (w == 4 && strncasecmp(s, "toml", 4) == 0) ||
        (w == 4 && strncasecmp(s, "yaml", 4) == 0) ||
        (w == 3 && strncasecmp(s, "yml", 3) == 0)) return CODE_LANG_INI;
    return CODE_LANG_OTHER;
}

static int is_ident_ch(unsigned char c) {
    return isalnum(c) || c == '_';
}

static int is_code_keyword(const char *w, size_t len, int lang) {
    static const char *const KW_SHELL[] = {
        "if", "then", "elif", "else", "fi", "for", "while", "until",
        "do", "done", "case", "esac", "in", "function", "return",
        "local", "export", "unset", "echo", "printf", "source",
        "exit", "true", "false", "foreach", "param", NULL
    };
    static const char *const KW_PHP[] = {
        "php", "declare", "strict_types", "namespace", "use", "class",
        "interface", "trait", "enum", "extends", "implements", "final",
        "abstract", "readonly", "public", "protected", "private", "set",
        "static", "const", "function", "fn", "return", "yield", "new",
        "match", "switch", "case", "default", "if", "elseif", "else",
        "for", "foreach", "as", "while", "do", "break", "continue",
        "try", "catch", "finally", "throw", "echo", "true", "false",
        "null", NULL
    };
    static const char *const KW_JSON[] = { "true", "false", "null", NULL };
    static const char *const KW_JS[] = {
        "const", "let", "var", "function", "return", "if", "else",
        "switch", "case", "default", "for", "of", "in", "while", "do",
        "break", "continue", "try", "catch", "finally", "throw", "new",
        "class", "extends", "import", "export", "from", "async", "await",
        "typeof", "instanceof", "true", "false", "null", "undefined", NULL
    };
    static const char *const KW_PY[] = {
        "def", "class", "return", "yield", "if", "elif", "else", "for",
        "while", "in", "not", "and", "or", "is", "import", "from", "as",
        "with", "try", "except", "finally", "raise", "pass", "break",
        "continue", "lambda", "async", "await", "True", "False", "None", NULL
    };
    static const char *const KW_C[] = {
        "if", "else", "for", "while", "do", "switch", "case", "default",
        "break", "continue", "return", "goto", "sizeof", "typedef",
        "struct", "union", "enum", "static", "extern", "const", "volatile",
        "inline", "void", "char", "short", "int", "long", "float", "double",
        "signed", "unsigned", "size_t", "ssize_t", "uint8_t", "uint16_t",
        "uint32_t", "uint64_t", "bool", "true", "false", "NULL", "class",
        "namespace", "template", "typename", "public", "private", "protected", NULL
    };
    static const char *const KW_SQL[] = {
        "select", "from", "where", "and", "or", "not", "in", "is", "null",
        "insert", "into", "values", "update", "set", "delete", "create",
        "alter", "drop", "table", "index", "view", "join", "inner", "left",
        "right", "full", "on", "as", "group", "by", "having", "order",
        "asc", "desc", "limit", "offset", "distinct", "union", "all",
        "case", "when", "then", "else", "end", "true", "false", NULL
    };
    const char *const *list = NULL;
    if (lang == CODE_LANG_SHELL) list = KW_SHELL;
    else if (lang == CODE_LANG_PHP) list = KW_PHP;
    else if (lang == CODE_LANG_JSON) list = KW_JSON;
    else if (lang == CODE_LANG_JS) list = KW_JS;
    else if (lang == CODE_LANG_PY) list = KW_PY;
    else if (lang == CODE_LANG_C) list = KW_C;
    else if (lang == CODE_LANG_SQL) list = KW_SQL;
    if (!list) return 0;
    int ci_match = (lang == CODE_LANG_PHP || lang == CODE_LANG_SHELL || lang == CODE_LANG_SQL);
    for (size_t i = 0; list[i]; i++) {
        if (strlen(list[i]) == len &&
            (ci_match ? strncasecmp(list[i], w, len) == 0 : memcmp(list[i], w, len) == 0)) {
            return 1;
        }
    }
    return 0;
}

static void paint_code_line(MdLine *ln, size_t raw_len, int lang) {
    const uint8_t c_body = g_code_body, c_str = g_code_str, c_cmt = g_code_cmt;
    const uint8_t c_flag = g_code_flag, c_kw = g_code_kw, c_var = g_code_var, c_op = g_code_op;
    const char *t = ln->utf8;
    int total = str_chars(t, strlen(t));
    if (total <= 0) return;
    if (lang == CODE_LANG_OTHER) {
        line_push_span(ln, 0, total - 1, c_body);
        return;
    }
    if (lang == CODE_LANG_DIFF) {
        uint8_t da = c_body;
        if (raw_len >= 2 && t[0] == '@' && t[1] == '@') da = c_flag;
        else if ((raw_len >= 3 && (memcmp(t, "+++", 3) == 0 || memcmp(t, "---", 3) == 0)) ||
                 (raw_len >= 5 && memcmp(t, "diff ", 5) == 0) ||
                 (raw_len >= 6 && memcmp(t, "index ", 6) == 0)) da = c_kw;
        else if (raw_len >= 1 && t[0] == '+') da = c_str;
        else if (raw_len >= 1 && t[0] == '-') da = c_op;
        int rc = (raw_len > 0) ? str_chars(t, raw_len) : 0;
        if (rc > 0) line_push_span(ln, 0, rc - 1, da);
        if (rc < total) line_push_span(ln, rc, total - 1, c_body);
        return;
    }
    if (lang == CODE_LANG_XML) {
        size_t bi = 0;
        int ci = 0, in_tag = 0;
        while (bi < raw_len) {
            char c = t[bi];
            if (c == '<' && bi + 3 < raw_len && memcmp(t + bi, "<!--", 4) == 0) {
                size_t j = bi + 4;
                while (j + 2 < raw_len && memcmp(t + j, "-->", 3) != 0) j++;
                size_t eb = (j + 2 < raw_len) ? j + 3 : raw_len;
                int cnt = str_chars(t + bi, eb - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_cmt);
                ci += cnt; bi = eb; continue;
            }
            if (c == '<') {
                int ol = (bi + 1 < raw_len && strchr("/?!", t[bi + 1])) ? 2 : 1;
                line_push_span(ln, ci, ci + ol - 1, c_op);
                ci += ol; bi += (size_t)ol;
                size_t ns = bi;
                while (bi < raw_len && (is_ident_ch((unsigned char)t[bi]) || strchr("-:.", t[bi]))) bi++;
                if (bi > ns) {
                    int nc = str_chars(t + ns, bi - ns);
                    line_push_span(ln, ci, ci + nc - 1, c_flag);
                    ci += nc;
                }
                in_tag = 1; continue;
            }
            if (in_tag && (c == '>' || (c == '/' && bi + 1 < raw_len && t[bi + 1] == '>'))) {
                int cl = (c == '/') ? 2 : 1;
                line_push_span(ln, ci, ci + cl - 1, c_op);
                ci += cl; bi += (size_t)cl; in_tag = 0; continue;
            }
            if (in_tag && (c == 0x22 || c == 0x27)) {
                size_t j = bi + 1;
                while (j < raw_len && t[j] != c) j++;
                if (j < raw_len) j++;
                int cnt = str_chars(t + bi, j - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_str);
                ci += cnt; bi = j; continue;
            }
            if (in_tag && c == '=') {
                line_push_span(ln, ci, ci, c_op);
                ci++; bi++; continue;
            }
            if (in_tag && (isalpha((unsigned char)c) || c == '_')) {
                size_t j = bi + 1;
                while (j < raw_len && (is_ident_ch((unsigned char)t[j]) || t[j] == '-' || t[j] == ':')) j++;
                int cnt = str_chars(t + bi, j - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_var);
                ci += cnt; bi = j; continue;
            }
            uint32_t cp = 0;
            bi += utf8_next(t + bi, raw_len - bi, &cp);
            line_push_span(ln, ci, ci, c_body);
            ci++;
        }
        if (ci < total) line_push_span(ln, ci, total - 1, c_body);
        return;
    }
    size_t bi = 0;
    int ci = 0, expect_cmd = (lang == CODE_LANG_SHELL), at_start = 1;
    while (bi < raw_len) {
        char c = t[bi];
        if (at_start && lang == CODE_LANG_C && c == 0x23) {
            size_t j = bi + 1;
            while (j < raw_len && isspace((unsigned char)t[j])) j++;
            while (j < raw_len && is_ident_ch((unsigned char)t[j])) j++;
            int cnt = str_chars(t + bi, j - bi);
            line_push_span(ln, ci, ci + cnt - 1, c_flag);
            ci += cnt; bi = j; at_start = 0; continue;
        }
        if (at_start && lang == CODE_LANG_INI && c == 0x5B) {
            size_t j = bi + 1;
            while (j < raw_len && t[j] != 0x5D) j++;
            if (j < raw_len) j++;
            int cnt = str_chars(t + bi, j - bi);
            line_push_span(ln, ci, ci + cnt - 1, c_flag);
            ci += cnt; bi = j; at_start = 0; continue;
        }
        if (at_start && lang == CODE_LANG_INI && (isalpha((unsigned char)c) || c == '_')) {
            size_t j = bi + 1;
            while (j < raw_len && (is_ident_ch((unsigned char)t[j]) || t[j] == '-' || t[j] == '.')) j++;
            size_t k = j;
            while (k < raw_len && isspace((unsigned char)t[k])) k++;
            if (k < raw_len && (t[k] == '=' || t[k] == ':')) {
                int cnt = str_chars(t + bi, j - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_var);
                ci += cnt; bi = j; at_start = 0; continue;
            }
        }
        if (!isspace((unsigned char)c)) at_start = 0;
        int hash_c = ((lang == CODE_LANG_SHELL || lang == CODE_LANG_PHP ||
                       lang == CODE_LANG_PY || lang == CODE_LANG_INI) &&
                      c == 0x23 && (bi == 0 || isspace((unsigned char)t[bi - 1])));
        int semi_c = (lang == CODE_LANG_INI && c == ';' && (bi == 0 || isspace((unsigned char)t[bi - 1])));
        int slash_c = ((lang == CODE_LANG_PHP || lang == CODE_LANG_JS ||
                        lang == CODE_LANG_JSON || lang == CODE_LANG_C) &&
                       c == '/' && bi + 1 < raw_len && t[bi + 1] == '/');
        int dash_c = (lang == CODE_LANG_SQL && c == '-' && bi + 1 < raw_len && t[bi + 1] == '-');
        if (hash_c || semi_c || slash_c || dash_c) {
            int rem = str_chars(t + bi, raw_len - bi);
            line_push_span(ln, ci, ci + rem - 1, c_cmt);
            ci += rem; bi = raw_len; break;
        }
        if ((lang == CODE_LANG_PHP || lang == CODE_LANG_JS ||
             lang == CODE_LANG_C || lang == CODE_LANG_SQL) &&
            c == '/' && bi + 1 < raw_len && t[bi + 1] == '*') {
            size_t j = bi + 2;
            while (j + 1 < raw_len && !(t[j] == '*' && t[j + 1] == '/')) j++;
            size_t end_b = (j + 1 < raw_len) ? j + 2 : raw_len;
            int cnt = str_chars(t + bi, end_b - bi);
            line_push_span(ln, ci, ci + cnt - 1, c_cmt);
            ci += cnt; bi = end_b; continue;
        }
        if (c == 0x22 || (c == 0x27 && lang != CODE_LANG_JSON)) {
            char q = c;
            size_t j = bi + 1;
            while (j < raw_len) {
                if (t[j] == 0x5C && j + 1 < raw_len) { j += 2; continue; }
                if (t[j] == q) { j++; break; }
                j++;
            }
            int cnt = str_chars(t + bi, j - bi);
            uint8_t sa = (lang == CODE_LANG_JSON && j - bi >= 4 && t[bi + 1] == '-') ? c_flag : c_str;
            line_push_span(ln, ci, ci + cnt - 1, sa);
            ci += cnt; bi = j; expect_cmd = 0; continue;
        }
        if (lang == CODE_LANG_SHELL && c == '$') {
            size_t j = bi + 1;
            if (j < raw_len && t[j] == '{') {
                while (j < raw_len && t[j] != '}') j++;
                if (j < raw_len) j++;
            } else if (j < raw_len && strchr("?#@*!$-0123456789", t[j])) j++;
            else while (j < raw_len && is_ident_ch((unsigned char)t[j])) j++;
            if (j > bi + 1) {
                int cnt = str_chars(t + bi, j - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_var);
                ci += cnt; bi = j; expect_cmd = 0; continue;
            }
        }
        if (lang == CODE_LANG_SHELL && (c == '|' || c == '&' || c == ';' || c == '>' || c == '<')) {
            size_t j = bi + 1;
            if (j < raw_len && t[j] == c && (c == '|' || c == '&' || c == '>')) j++;
            int cnt = (int)(j - bi);
            line_push_span(ln, ci, ci + cnt - 1, c_op);
            ci += cnt; bi = j;
            if (c == '|' || c == '&' || c == ';') expect_cmd = 1;
            continue;
        }
        if ((lang == CODE_LANG_SHELL || lang == CODE_LANG_PHP) && c == '-' &&
            (bi == 0 || isspace((unsigned char)t[bi - 1])) &&
            bi + 1 < raw_len && (t[bi + 1] == '-' || isalnum((unsigned char)t[bi + 1]))) {
            size_t j = bi + 1;
            while (j < raw_len && (is_ident_ch((unsigned char)t[j]) || t[j] == '-')) j++;
            int cnt = str_chars(t + bi, j - bi);
            line_push_span(ln, ci, ci + cnt - 1, c_flag);
            ci += cnt; bi = j; continue;
        }
        if (lang == CODE_LANG_SHELL && expect_cmd && !isspace((unsigned char)c)) {
            size_t j = bi;
            while (j < raw_len && !isspace((unsigned char)t[j]) &&
                   !strchr("|&;><$=", t[j]) && t[j] != 0x22 && t[j] != 0x27) j++;
            if (j < raw_len && t[j] == '=') {
                int cnt = str_chars(t + bi, j - bi);
                line_push_span(ln, ci, ci + cnt - 1, c_var);
                line_push_span(ln, ci + cnt, ci + cnt, c_op);
                ci += cnt + 1; bi = j + 1; continue;
            }
            if (j > bi) {
                int cnt = str_chars(t + bi, j - bi);
                uint8_t ca = is_code_keyword(t + bi, j - bi, lang) ? c_kw : c_flag;
                line_push_span(ln, ci, ci + cnt - 1, ca);
                ci += cnt; bi = j; expect_cmd = 0; continue;
            }
        }
        if ((isalpha((unsigned char)c) || c == '_') &&
            (bi == 0 || (!is_ident_ch((unsigned char)t[bi - 1]) && t[bi - 1] != '-'))) {
            size_t j = bi + 1;
            while (j < raw_len && is_ident_ch((unsigned char)t[j])) j++;
            if (j == raw_len || t[j] != '-') {
                int cnt = (int)(j - bi);
                line_push_span(ln, ci, ci + cnt - 1, is_code_keyword(t + bi, j - bi, lang) ? c_kw : c_body);
                ci += cnt; bi = j; continue;
            }
        }
        uint32_t cp = 0;
        bi += utf8_next(t + bi, raw_len - bi, &cp);
        line_push_span(ln, ci, ci, c_body);
        ci++;
    }
    if (ci < total) line_push_span(ln, ci, total - 1, c_body);
}

uint32_t g_md_hover_fg = 0x000000;
uint32_t g_md_hover_bg = 0x00FF00;
uint32_t g_md_hover_url_fg = 0x000000;
uint32_t g_md_hover_url_bg = 0xFFFF00;

unsigned char g_md_fg_rgb[16][3];
unsigned char g_md_bg_rgb[16][3];

static const unsigned char DEF_FG_RGB[16][3] = {
    { 0x00, 0x00, 0x00 }, { 0x00, 0x00, 0xA0 }, { 0x00, 0xA0, 0x00 }, { 0x00, 0xA0, 0xA0 },
    { 0xA0, 0x00, 0x00 }, { 0xA0, 0x00, 0xA0 }, { 0xA0, 0xA0, 0x00 }, { 0xC0, 0xC0, 0xC0 },
    { 0x80, 0x80, 0x80 }, { 0x00, 0x00, 0xFF }, { 0x00, 0xFF, 0x00 }, { 0x00, 0xFF, 0xFF },
    { 0xFF, 0x00, 0x00 }, { 0xFF, 0x00, 0xFF }, { 0xFF, 0xFF, 0x00 }, { 0xFF, 0xFF, 0xFF },
};

static const unsigned char DEF_BG_RGB[16][3] = {
    { 0x00, 0x00, 0x00 }, { 0x00, 0x30, 0x70 }, { 0x00, 0x80, 0x00 }, { 0x00, 0x80, 0x80 },
    { 0x80, 0x00, 0x00 }, { 0x80, 0x00, 0x80 }, { 0x80, 0x80, 0x00 }, { 0xC0, 0xC0, 0xC0 },
    { 0x80, 0x80, 0x80 }, { 0x00, 0x00, 0xFF }, { 0x00, 0xFF, 0x00 }, { 0x00, 0xFF, 0xFF },
    { 0xFF, 0x00, 0x00 }, { 0xFF, 0x00, 0xFF }, { 0xFF, 0xFF, 0x00 }, { 0xFF, 0xFF, 0xFF },
};

static int parse_rgb_token(const char **pp, unsigned char out[3]) {
    const char *q = *pp;
    while (*q == 0x20 || *q == 0x09) q++;
    if (*q != 0x23) return 0;
    for (int i = 1; i <= 6; i++) {
        if (!isxdigit((unsigned char)q[i])) return 0;
    }
    char hex[7];
    memcpy(hex, q + 1, 6);
    hex[6] = 0;
    unsigned long v = strtoul(hex, NULL, 16);
    out[0] = (unsigned char)((v >> 16) & 0xFF);
    out[1] = (unsigned char)((v >> 8) & 0xFF);
    out[2] = (unsigned char)(v & 0xFF);
    *pp = q + 7;
    return 1;
}

uint32_t g_md_fold_fg = 0x000000;
uint32_t g_md_fold_bg = 0xD7AF00;
static int g_tab_size = 4;
int g_md_right_margin = 7;
static int g_fold_auto = 0;

static void apply_color_config(Palette *pal, uint8_t heads[6]) {
    memcpy(g_md_fg_rgb, DEF_FG_RGB, sizeof(g_md_fg_rgb));
    memcpy(g_md_bg_rgb, DEF_BG_RGB, sizeof(g_md_bg_rgb));
    memset(g_key_has_fg, 0, sizeof(g_key_has_fg));
    memset(g_key_has_bg, 0, sizeof(g_key_has_bg));
    g_md_hover_fg = 0x000000;
    g_md_hover_bg = 0x00FF00;
    g_md_hover_url_fg = 0x000000;
    g_md_hover_url_bg = 0xFFFF00;
    g_md_fold_fg = 0x000000;
    g_md_fold_bg = 0xD7AF00;
    g_code_body = 0x0B; g_code_str = 0x0A; g_code_cmt = 0x03;
    g_code_flag = 0x0E; g_code_kw  = 0x0F; g_code_var = 0x0D; g_code_op = 0x0C;

    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char cands[2][1024];
    size_t ncand = 0;
    if (xdg && *xdg) {
        int n = snprintf(cands[ncand], sizeof(cands[0]), "%s/far2l/plugins/mdview/mdview.conf", xdg);
        if (n > 0 && (size_t)n < sizeof(cands[0])) ncand++;
        n = snprintf(cands[ncand], sizeof(cands[0]), "%s/far2l/mdview.conf", xdg);
        if (n > 0 && (size_t)n < sizeof(cands[0])) ncand++;
    } else if (home && *home) {
        int n = snprintf(cands[ncand], sizeof(cands[0]), "%s/.config/far2l/plugins/mdview/mdview.conf", home);
        if (n > 0 && (size_t)n < sizeof(cands[0])) ncand++;
        n = snprintf(cands[ncand], sizeof(cands[0]), "%s/.config/far2l/mdview.conf", home);
        if (n > 0 && (size_t)n < sizeof(cands[0])) ncand++;
    }
    FILE *fp = NULL;
    for (size_t ci = 0; ci < ncand; ci++) {
        fp = fopen(cands[ci], "rb");
        if (fp) break;
    }
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *k = line;
        while (*k == ' ' || *k == '\t') k++;
        if (*k == '\0' || *k == '#' || *k == ';' || *k == '\n' || *k == '\r') continue;
        char *eq = strchr(k, '=');
        if (eq) {
            const char *ks = eq;
            while (ks > line && (ks[-1] == ' ' || ks[-1] == 0x09)) ks--;
            const char *kb = line;
            while (kb < ks && (*kb == ' ' || *kb == 0x09)) kb++;
            if ((size_t)(ks - kb) == 9 && strncasecmp(kb, "fold_auto", 9) == 0) {
                const char *vs = eq + 1;
                while (*vs == ' ' || *vs == 0x09) vs++;
                char *ep = NULL;
                long fv = strtol(vs, &ep, 10);
                if (ep > vs && fv >= 0 && fv <= 10000) g_fold_auto = (int)fv;
                continue;
            }
            if ((size_t)(ks - kb) == 12 && strncasecmp(kb, "right_margin", 12) == 0) {
                const char *vs = eq + 1;
                while (*vs == ' ' || *vs == 0x09) vs++;
                char *ep = NULL;
                long rv = strtol(vs, &ep, 10);
                if (ep > vs && rv >= 0 && rv <= 500) g_md_right_margin = (int)rv;
                continue;
            }
            if ((size_t)(ks - kb) == 8 && strncasecmp(kb, "tab_size", 8) == 0) {
                const char *vs = eq + 1;
                while (*vs == ' ' || *vs == 0x09) vs++;
                char *ep = NULL;
                long tv = strtol(vs, &ep, 10);
                if (ep > vs && tv >= 1 && tv <= 16) g_tab_size = (int)tv;
                continue;
            }
        }

        if (!eq) continue;
        char *kend = eq;
        while (kend > k && (kend[-1] == ' ' || kend[-1] == '\t')) kend--;
        *kend = '\0';
        const char *vp = eq + 1;
        unsigned char c1[3], c2[3];
        if (parse_rgb_token(&vp, c1)) {
            int has_c2 = parse_rgb_token(&vp, c2);
            if ((strncasecmp(k, "fg", 2) == 0 || strncasecmp(k, "bg", 2) == 0) && isdigit((unsigned char)k[2])) {
                char *ep = NULL;
                unsigned long idx = strtoul(k + 2, &ep, 10);
                if (*ep == '\0' && idx < 16) {
                    memcpy((k[0] == 'f' || k[0] == 'F') ? g_md_fg_rgb[idx] : g_md_bg_rgb[idx], c1, 3);
                }
                continue;
            }
            uint8_t *slot = NULL;
            uint8_t *fg_idx = NULL;
            if (strcasecmp(k, "h1") == 0) slot = &heads[0];
            else if (strcasecmp(k, "h2") == 0) slot = &heads[1];
            else if (strcasecmp(k, "h3") == 0) slot = &heads[2];
            else if (strcasecmp(k, "h4") == 0) slot = &heads[3];
            else if (strcasecmp(k, "h5") == 0) slot = &heads[4];
            else if (strcasecmp(k, "h6") == 0) slot = &heads[5];
            else if (strcasecmp(k, "code") == 0) slot = &pal->code;
            else if (strcasecmp(k, "th") == 0) slot = &pal->th;
            else if (strcasecmp(k, "pipe") == 0) slot = &pal->pipe;
            else if (strcasecmp(k, "frame") == 0) slot = &pal->frame;
            else if (strcasecmp(k, "code_op") == 0) slot = &g_code_op;
            else if (strcasecmp(k, "code_var") == 0) slot = &g_code_var;
            else if (strcasecmp(k, "code_kw") == 0) slot = &g_code_kw;
            else if (strcasecmp(k, "code_flag") == 0) slot = &g_code_flag;
            else if (strcasecmp(k, "code_cmt") == 0) slot = &g_code_cmt;
            else if (strcasecmp(k, "code_str") == 0) slot = &g_code_str;
            else if (strcasecmp(k, "code_body") == 0) slot = &g_code_body;
            else if (strcasecmp(k, "strong") == 0) fg_idx = &pal->strong;
            else if (strcasecmp(k, "em") == 0) fg_idx = &pal->em;
            else if (strcasecmp(k, "link") == 0) fg_idx = &pal->link;
            else if (strcasecmp(k, "url") == 0) fg_idx = &pal->url;
            else if (strcasecmp(k, "strike") == 0) fg_idx = &pal->strike;
            else if (strcasecmp(k, "dim") == 0) fg_idx = &pal->dim;
            else if (strcasecmp(k, "task") == 0) fg_idx = &pal->task;
            else if (strcasecmp(k, "done") == 0) fg_idx = &pal->done;
            else if (strcasecmp(k, "bg") == 0) memcpy(g_md_bg_rgb[pal->bg & 0x0F], c1, 3);

            if (strcasecmp(k, "fold") == 0) {
                g_md_fold_fg = rgb_pack3(c1);
                if (has_c2) g_md_fold_bg = rgb_pack3(c2);
                continue;
            }
        if (strcasecmp(k, "hover") == 0) {
                g_md_hover_fg = rgb_pack3(c1);
                if (has_c2) g_md_hover_bg = rgb_pack3(c2);
                continue;
            }
            if (strcasecmp(k, "hover_url") == 0) {
                g_md_hover_url_fg = rgb_pack3(c1);
                if (has_c2) g_md_hover_url_bg = rgb_pack3(c2);
                continue;
            }
            int ck = CK_NONE;
            if (strcasecmp(k, "h1") == 0) ck = CK_H1;
            else if (strcasecmp(k, "h2") == 0) ck = CK_H2;
            else if (strcasecmp(k, "h3") == 0) ck = CK_H3;
            else if (strcasecmp(k, "h4") == 0) ck = CK_H4;
            else if (strcasecmp(k, "h5") == 0) ck = CK_H5;
            else if (strcasecmp(k, "h6") == 0) ck = CK_H6;
            else if (strcasecmp(k, "strong") == 0) ck = CK_STRONG;
            else if (strcasecmp(k, "em") == 0) ck = CK_EM;
            else if (strcasecmp(k, "link") == 0) ck = CK_LINK;
            else if (strcasecmp(k, "url") == 0) ck = CK_URL;
            else if (strcasecmp(k, "strike") == 0) ck = CK_STRIKE;
            else if (strcasecmp(k, "dim") == 0) ck = CK_DIM;
            else if (strcasecmp(k, "task") == 0) ck = CK_TASK;
            else if (strcasecmp(k, "done") == 0) ck = CK_DONE;
            else if (strcasecmp(k, "code") == 0) ck = CK_CODE;
            else if (strcasecmp(k, "th") == 0) ck = CK_TH;
            else if (strcasecmp(k, "pipe") == 0) ck = CK_PIPE;
            else if (strcasecmp(k, "frame") == 0) ck = CK_FRAME;
            else if (strcasecmp(k, "bg") == 0) ck = CK_BG;
            else if (strcasecmp(k, "code_body") == 0) ck = CK_CBODY;
            else if (strcasecmp(k, "code_str") == 0) ck = CK_CSTR;
            else if (strcasecmp(k, "code_cmt") == 0) ck = CK_CCMT;
            else if (strcasecmp(k, "code_flag") == 0) ck = CK_CFLAG;
            else if (strcasecmp(k, "code_kw") == 0) ck = CK_CKW;
            else if (strcasecmp(k, "code_var") == 0) ck = CK_CVAR;
            else if (strcasecmp(k, "code_op") == 0) ck = CK_COP;
            if (ck != CK_NONE) {
                if (ck == CK_BG) {
                    g_key_bg[CK_BG] = rgb_pack3(c1);
                    g_key_has_bg[CK_BG] = 1;
                } else {
                    g_key_fg[ck] = rgb_pack3(c1);
                    g_key_has_fg[ck] = 1;
                    if (has_c2) {
                        g_key_bg[ck] = rgb_pack3(c2);
                        g_key_has_bg[ck] = 1;
                    }
                }
            } else if (slot) {
                memcpy(g_md_fg_rgb[*slot & 0x0F], c1, 3);
                if (has_c2) memcpy(g_md_bg_rgb[(*slot >> 4) & 0x0F], c2, 3);
            } else if (fg_idx) {
                memcpy(g_md_fg_rgb[*fg_idx & 0x0F], c1, 3);
            }
            continue;
        }
        char *endp = NULL;
        unsigned long val = strtoul(eq + 1, &endp, 16);
        if (endp == eq + 1 || val > 0xFF) continue;
        uint8_t b = (uint8_t)val;
        if (strcasecmp(k, "h1") == 0) heads[0] = b;
        else if (strcasecmp(k, "h2") == 0) heads[1] = b;
        else if (strcasecmp(k, "h3") == 0) heads[2] = b;
        else if (strcasecmp(k, "h4") == 0) heads[3] = b;
        else if (strcasecmp(k, "h5") == 0) heads[4] = b;
        else if (strcasecmp(k, "h6") == 0) heads[5] = b;
        else if (strcasecmp(k, "bg") == 0) pal->bg = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "strong") == 0) pal->strong = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "em") == 0) pal->em = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "link") == 0) pal->link = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "url") == 0) pal->url = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "strike") == 0) pal->strike = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "dim") == 0) pal->dim = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "task") == 0) pal->task = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "done") == 0) pal->done = (uint8_t)(b & 0x0F);
        else if (strcasecmp(k, "code") == 0) pal->code = b;
        else if (strcasecmp(k, "th") == 0) pal->th = b;
        else if (strcasecmp(k, "pipe") == 0) pal->pipe = b;
        else if (strcasecmp(k, "frame") == 0) pal->frame = b;
        else if (strcasecmp(k, "code_op") == 0) g_code_op = b;
        else if (strcasecmp(k, "code_var") == 0) g_code_var = b;
        else if (strcasecmp(k, "code_kw") == 0) g_code_kw = b;
        else if (strcasecmp(k, "code_flag") == 0) g_code_flag = b;
        else if (strcasecmp(k, "code_cmt") == 0) g_code_cmt = b;
        else if (strcasecmp(k, "code_str") == 0) g_code_str = b;
        else if (strcasecmp(k, "code_body") == 0) g_code_body = b;
    }
    fclose(fp);
}

static int match_html_tag(const char *p, const char *name, size_t *after_out) {
    if (*p != '<') return 0;
    size_t nlen = strlen(name);
    if (strncasecmp(p + 1, name, nlen) != 0) return 0;
    char next = p[1 + nlen];
    if (next != '>' && next != '/' && !isspace((unsigned char)next)) return 0;
    const char *q = p + 1 + nlen;
    char quote = 0;
    while (*q) {
        if (quote) {
            if (*q == quote) quote = 0;
        } else if (*q == 0x22 || *q == 0x27) {
            quote = *q;
        } else if (*q == '>') {
            if (after_out) *after_out = (size_t)((q + 1) - p);
            return 1;
        }
        q++;
    }
    return 0;
}

static int parse_ol_start(const char *tag, size_t tag_len) {
    const char *q = tag;
    const char *end = tag + tag_len;
    while (q + 6 < end) {
        if (isspace((unsigned char)*q) && strncasecmp(q + 1, "start", 5) == 0) {
            const char *v = q + 6;
            while (v < end && isspace((unsigned char)*v)) v++;
            if (v < end && *v == '=') {
                v++;
                while (v < end && isspace((unsigned char)*v)) v++;
                if (v < end && (*v == 0x22 || *v == 0x27)) v++;
                char *ep = NULL;
                long num = strtol(v, &ep, 10);
                if (ep > v && num >= 0 && num < 100000) return (int)num;
            }
        }
        q++;
    }
    return 1;
}

static size_t strip_closing_li(char *buf, size_t len) {
    while (len > 0 && isspace((unsigned char)buf[len - 1])) len--;
    if (len >= 5 && strncasecmp(buf + len - 5, "</li>", 5) == 0) {
        len -= 5;
        while (len > 0 && isspace((unsigned char)buf[len - 1])) len--;
    }
    buf[len] = 0;
    return len;
}

static char *make_heading_slug(const char *utf8, size_t len, const MdDoc *doc) {
    Buf b = { 0 };
    size_t bi = 0;
    int prev_dash = 0;
    while (bi < len) {
        uint32_t cp = 0;
        size_t adv = utf8_next(utf8 + bi, len - bi, &cp);
        if (adv == 0) break;
        bi += adv;
        if (cp >= 'A' && cp <= 'Z') cp += 32;
        else if (cp >= 0x0410 && cp <= 0x042F) cp += 0x20;
        else if (cp == 0x0401) cp = 0x0451;
        int is_word = (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9') ||
                      cp == '_' || (cp >= 0x0430 && cp <= 0x044F) || cp == 0x0451;
        if (is_word) {
            if (cp < 0x80) {
                buf_putc(&b, (char)cp);
            } else {
                buf_putc(&b, (char)(0xC0 | (cp >> 6)));
                buf_putc(&b, (char)(0x80 | (cp & 0x3F)));
            }
            prev_dash = 0;
        } else if ((cp == ' ' || cp == 0x09 || cp == '-') && b.len > 0 && !prev_dash) {
            buf_putc(&b, '-');
            prev_dash = 1;
        }
    }
    while (b.len > 0 && b.data[b.len - 1] == '-') b.len--;
    if (b.len == 0) {
        buf_free(&b);
        return strdup("");
    }
    buf_putc(&b, 0);
    int dup = 0;
    for (size_t i = 0; i < doc->anchors_len; i++) {
        if (strcmp(doc->anchors[i].slug, b.data) == 0) dup++;
    }
    if (dup == 0) return b.data;
    size_t cap = b.len + 16;
    char *out = malloc(cap);
    if (out) snprintf(out, cap, "%s-%d", b.data, dup);
    buf_free(&b);
    return out;
}

static void doc_add_anchor(MdDoc *doc, const char *utf8, size_t len, int level, int line_no) {
    char *slug = make_heading_slug(utf8, len, doc);
    if (!slug || !slug[0]) {
        free(slug);
        return;
    }
    char *title = strndup(utf8, len);
    if (!title) {
        free(slug);
        return;
    }
    MdAnchor *np = realloc(doc->anchors, (doc->anchors_len + 1) * sizeof(*np));
    if (!np) {
        free(slug);
        free(title);
        return;
    }
    doc->anchors = np;
    doc->anchors[doc->anchors_len].slug = slug;
    doc->anchors[doc->anchors_len].title = title;
    doc->anchors[doc->anchors_len].level = level;
    doc->anchors[doc->anchors_len].line = line_no;
    doc->anchors_len++;
}

static const unsigned char *g_fold_flags = NULL;
static size_t g_fold_count = 0;

void md_reload_config(void) {
    Palette dummy = PALETTES[MD_THEME_BLUE];
    uint8_t heads[6] = { 0x3F, 0x2F, 0x6F, 0x4F, 0x8F, 0x5F };
    apply_color_config(&dummy, heads);
}

void md_set_folded_blocks(const unsigned char *flags, size_t count) {
    g_fold_flags = flags;
    g_fold_count = count;
}

static char *expand_code_tabs(const char *src, int tab_w) {
    if (!src || tab_w <= 0 || strchr(src, 0x09) == NULL) return NULL;
    Buf b = { 0 };
    int col = 0;
    for (const char *q = src; *q; ) {
        if (*q == 0x09) {
            int sp = tab_w - (col % tab_w);
            for (int k = 0; k < sp; k++) buf_putc(&b, ' ');
            col += sp;
            q++;
        } else {
            uint32_t cp = 0;
            size_t adv = utf8_next(q, strlen(q), &cp);
            if (adv == 0) break;
            buf_put(&b, q, adv);
            int dw = wcwidth((wchar_t)cp);
            col += (dw > 0) ? dw : 1;
            q += adv;
        }
    }
    buf_putc(&b, 0);
    return b.data;
}

static int is_block_folded_lines(size_t idx, int line_cnt) {
    if (g_fold_flags && idx < g_fold_count && g_fold_flags[idx] != 0) {
        return g_fold_flags[idx] == 1;
    }
    return (g_fold_auto > 0 && line_cnt >= g_fold_auto);
}

static void doc_add_code_block(MdDoc *doc, int start_line, int end_line, const Buf *raw) {
    if (!doc || !raw) return;
    MdCodeBlock *np = realloc(doc->code_blocks, (doc->code_blocks_len + 1) * sizeof(*np));
    if (!np) return;
    doc->code_blocks = np;
    char *txt = malloc(raw->len + 1);
    if (!txt) return;
    if (raw->len > 0 && raw->data) memcpy(txt, raw->data, raw->len);
    txt[raw->len] = 0;
    doc->code_blocks[doc->code_blocks_len].start_line = start_line;
    doc->code_blocks[doc->code_blocks_len].end_line = end_line;
    doc->code_blocks[doc->code_blocks_len].text = txt;
    doc->code_blocks_len++;
}

static int has_hard_break(const char *line) {
    size_t n = strlen(line);
    if (n >= 2 && line[n - 1] == ' ' && line[n - 2] == ' ') return 1;
    size_t bs = 0;
    while (bs < n && line[n - 1 - bs] == 0x5C) bs++;
    return (bs % 2) == 1;
}

int md_render_doc(const char *const *src_lines,
                  size_t src_count,
                  int width,
                  MdLang lang,
                  MdTheme theme,
                  MdDoc *out) {
    memset(out, 0, sizeof(*out));
    if (width < 20) width = 20;
    static const uint8_t DEF_HEADS[3][6] = {
        [MD_THEME_BLUE]  = { 0x3F, 0x2F, 0x6F, 0x4F, 0x8F, 0x5F },
        [MD_THEME_BLACK] = { 0x3F, 0x2F, 0x6F, 0x4F, 0x8F, 0x5F },
        [MD_THEME_WHITE] = { 0x1F, 0x3F, 0x2F, 0x60, 0x4F, 0x70 },
    };
    Palette pal_val = PALETTES[theme];
    uint8_t heads[6];
    memcpy(heads, DEF_HEADS[theme], sizeof(heads));
    apply_color_config(&pal_val, heads);
    const Palette *pal = &pal_val;
    const Labels *lbl = &LABELS[lang];
    static const char *const BULLETS[3] = { "•", "◦", "▪" };
    static const char *const ALERT_KEYS[5] = { "NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION" };

    refs_collect(src_lines, src_count);
    footnotes_collect(src_lines, src_count);
    int active_alert = 0;
    size_t fence_idx = 0;
    int html_list_depth = 0;
    int html_list_ordered[16] = { 0 };
    int html_list_num[16] = { 0 };
    size_t i = 0;
    if (src_count >= 3 && strcmp(src_lines[0], "---") == 0) {
        size_t fm_end = 0;
        for (size_t k = 1; k < src_count && k <= 64; k++) {
            if (strcmp(src_lines[k], "---") == 0 || strcmp(src_lines[k], "...") == 0) {
                fm_end = k;
                break;
            }
        }
        if (fm_end > 1) {
            size_t fm_idx = fence_idx++;
            int folded = is_block_folded_lines(fm_idx, (int)(fm_end - 1));
            int cb_start = (int)out->lines_len;
            Buf cb_raw = { 0 };
            for (size_t k = 1; k < fm_end; k++) {
                if (cb_raw.len > 0) buf_putc(&cb_raw, 0x0A);
                buf_puts(&cb_raw, src_lines[k]);
            }
            if (folded) {
                char summary[160];
                const char *unit = (lang == MD_LANG_RU) ? "строк" : "lines";
                const char *hint = (lang == MD_LANG_RU)
                                       ? "[Space — развернуть] "
                                       : "[Space — unfold] ";
                snprintf(summary, sizeof(summary), " ▶ [СВЁРНУТО] yaml (%d %s)",
                         (int)(fm_end - 1), unit);
                Buf padded = { 0 };
                buf_puts(&padded, summary);
                int sw = str_dwidth(summary, strlen(summary));
                int hw = str_dwidth(hint, strlen(hint));
                while (sw + hw < width) { buf_putc(&padded, ' '); sw++; }
                if (sw + hw <= width) buf_puts(&padded, hint);
                else while (sw < width) { buf_putc(&padded, ' '); sw++; }
                MdLine *fln = doc_add_line(out, padded.data ? padded.data : "", padded.len);
                if (fln) {
                    int tot = str_chars(fln->utf8, strlen(fln->utf8));
                    if (tot > 0) {
                        line_push_span_rgb(fln, 0, tot - 1, 0xE0, g_md_fold_fg, g_md_fold_bg);
                    }
                }
                buf_free(&padded);
            } else {
                for (size_t k = 1; k < fm_end; k++) {
                    const char *ln_txt = src_lines[k];
                    char *exp = expand_code_tabs(ln_txt, g_tab_size);
                    const char *use = exp ? exp : ln_txt;
                    size_t ulen = strlen(use);
                    Buf padded = { 0 };
                    buf_put(&padded, use, ulen);
                    int dw = str_dwidth(use, ulen);
                    while (dw < width) { buf_putc(&padded, ' '); dw++; }
                    MdLine *ml = doc_add_line(out, padded.data ? padded.data : "", padded.len);
                    if (ml) paint_code_line(ml, CODE_LANG_INI, ulen);
                    buf_free(&padded);
                    free(exp);
                }
            }
            int cb_end = (out->lines_len > 0) ? (int)(out->lines_len - 1) : cb_start;
            doc_add_code_block(out, cb_start, cb_end, &cb_raw);
            buf_free(&cb_raw);
            doc_add_line(out, "", 0);
            i = fm_end + 1;
        }
    }
    while (i < src_count) {
        const char *l = src_lines[i];
        if (i == 0 && (unsigned char)l[0] == 0xEF &&
            (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) {
            l += 3;
        }
        if (is_blank_line(l)) {
            if (out->lines_len > 0 && !is_blank_line(out->lines[out->lines_len - 1].utf8)) {
                doc_add_line(out, "", 0);
            }
            i++;
            continue;
        }
        char fch = 0;
        int flen = fence_len(l, &fch);
        if (flen > 0) {
            uint8_t fmark = 0x03; /* #00A0A0 на #000000 */
            uint8_t flang = 0x0E; /* #FFFF00 на #000000 */
            uint8_t fbody = 0x0B; /* #00FFFF на #000000 */
            const char *fp = l;
            while (*fp == ' ') fp++;
            int code_lang = detect_fence_lang(fp + flen, strlen(fp + flen));
            size_t cur_cb_idx = fence_idx++;
            char lang_tag[48] = { 0 };
            {
                const char *ls = fp + flen;
                while (*ls == ' ' || *ls == 0x09) ls++;
                size_t ll = 0;
                while (ls[ll] && !isspace((unsigned char)ls[ll]) && ll + 1 < sizeof(lang_tag)) {
                    lang_tag[ll] = ls[ll];
                    ll++;
                }
            }
            size_t pre_lines = out->lines_len;
            int cb_start = (int)out->lines_len;
            Buf cb_raw = { 0 };
            int body_line_count = 0;
            Buf hb = { 0 };
            buf_puts(&hb, l);
            int hw = str_dwidth(hb.data ? hb.data : "", hb.len);
            while (hw < width) { buf_putc(&hb, ' '); hw++; }
            MdLine *hl = doc_add_line(out, hb.data ? hb.data : "", hb.len);
            if (hl && hl->utf8) {
                int lead = (int)(fp - l);
                int total = str_chars(hl->utf8, hb.len);
                int lang_end = lead + flen;
                while (lang_end < total && hl->utf8[lang_end] != ' ' && hl->utf8[lang_end] != '\0') {
                    lang_end++;
                }
                if (total > 0) {
                    line_push_span(hl, 0, lead + flen - 1, fmark);
                    if (lang_end > lead + flen) {
                        line_push_span(hl, lead + flen, lang_end - 1, flang);
                    }
                    if (lang_end < total) {
                        line_push_span(hl, lang_end, total - 1, fbody);
                    }
                }
            }
            buf_free(&hb);
            i++;
            while (i < src_count) {
                const char *orig_x = src_lines[i++];
                char *exp_x = expand_code_tabs(orig_x, g_tab_size);
                const char *x = exp_x ? exp_x : orig_x;
                size_t raw_len = strlen(x);
                char endch = 0;
                int elen = fence_len(x, &endch);
                int is_end = (elen >= flen && endch == fch);
                Buf cb = { 0 };
                buf_puts(&cb, x);
                int cw = str_dwidth(cb.data ? cb.data : "", cb.len);
                while (cw < width) { buf_putc(&cb, ' '); cw++; }
                MdLine *cl = doc_add_line(out, cb.data ? cb.data : "", cb.len);
                if (cl && cl->utf8) {
                    if (is_end) {
                        int nch = str_chars(cl->utf8, cb.len);
                        if (nch > 0) line_push_span(cl, 0, nch - 1, fmark);
                    } else {
                        paint_code_line(cl, raw_len, code_lang);
                    }
                }
                buf_free(&cb);
                if (!is_end) {
                    body_line_count++;
                    if (cb_raw.len > 0) buf_putc(&cb_raw, 0x0A);
                    if (orig_x[0] != '\0') buf_puts(&cb_raw, orig_x);
                }
                free(exp_x);
                if (is_end) break;
            }
            int raw_lines = 0;
            if (cb_raw.len > 0 && cb_raw.data) {
                raw_lines = 1;
                for (size_t ri = 0; ri < cb_raw.len; ri++) {
                    if (cb_raw.data[ri] == 0x0A) raw_lines++;
                }
            }
            body_line_count = raw_lines;
            if (is_block_folded_lines(cur_cb_idx, raw_lines)) {
                while (out->lines_len > pre_lines) {
                    MdLine *rm = &out->lines[--out->lines_len];
                    free(rm->utf8);
                    free(rm->spans);
                }
                char summary[160];
                const char *unit = (lang == MD_LANG_RU) ? "строк" : "lines";
                const char *hint = (lang == MD_LANG_RU)
                                       ? "[Space — развернуть] "
                                       : "[Space — unfold] ";
                snprintf(summary, sizeof(summary), " ▶ [СВЁРНУТО] ```%s (%d %s)",
                         lang_tag, body_line_count, unit);
                Buf padded = { 0 };
                buf_puts(&padded, summary);
                int sw = str_dwidth(summary, strlen(summary));
                int hw = str_dwidth(hint, strlen(hint));
                while (sw + hw < width) { buf_putc(&padded, ' '); sw++; }
                if (sw + hw <= width) buf_puts(&padded, hint);
                else while (sw < width) { buf_putc(&padded, ' '); sw++; }
                MdLine *fln = doc_add_line(out, padded.data ? padded.data : "", padded.len);
                if (fln) {
                    int tot = str_chars(fln->utf8, strlen(fln->utf8));
                    if (tot > 0) {
                        line_push_span_rgb(fln, 0, tot - 1, 0xE0, g_md_fold_fg, g_md_fold_bg);
                    }
                }
                buf_free(&padded);
            }
            int cb_end = (out->lines_len > 0) ? (int)(out->lines_len - 1) : cb_start;
            doc_add_code_block(out, cb_start, cb_end, &cb_raw);
            buf_free(&cb_raw);
            continue;
        }
        const char *p = l;
        while (*p == ' ') p++;
        if (*p == '|' && i + 1 < src_count) {
            const char *nx = src_lines[i + 1];
            while (*nx == ' ') nx++;
            if (*nx == '|' || is_delim_row(nx)) {
                size_t j = i;
                while (j < src_count) {
                    const char *t = src_lines[j];
                    while (*t == ' ') t++;
                    if (*t != '|') break;
                    j++;
                }
                size_t tbl_idx = fence_idx++;
                int tbl_rows = (int)(j - i);
                int cb_start = (int)out->lines_len;
                Buf cb_raw = { 0 };
                for (size_t tr = i; tr < j; tr++) {
                    if (cb_raw.len > 0) buf_putc(&cb_raw, 0x0A);
                    buf_puts(&cb_raw, src_lines[tr]);
                }
                if (is_block_folded_lines(tbl_idx, tbl_rows)) {
                    char summary[160];
                    const char *unit = (lang == MD_LANG_RU) ? "строк" : "lines";
                    const char *hint = (lang == MD_LANG_RU)
                                           ? "[Space — развернуть] "
                                           : "[Space — unfold] ";
                    snprintf(summary, sizeof(summary), " ▶ [СВЁРНУТО] table (%d %s)",
                             tbl_rows, unit);
                    Buf padded = { 0 };
                    buf_puts(&padded, summary);
                    int sw = str_dwidth(summary, strlen(summary));
                    int hw = str_dwidth(hint, strlen(hint));
                    while (sw + hw < width) { buf_putc(&padded, ' '); sw++; }
                    if (sw + hw <= width) buf_puts(&padded, hint);
                    else while (sw < width) { buf_putc(&padded, ' '); sw++; }
                    MdLine *fln = doc_add_line(out, padded.data ? padded.data : "", padded.len);
                    if (fln) {
                        int tot = str_chars(fln->utf8, strlen(fln->utf8));
                        if (tot > 0) {
                            line_push_span_rgb(fln, 0, tot - 1, 0xE0, g_md_fold_fg, g_md_fold_bg);
                        }
                    }
                    buf_free(&padded);
                } else {
                    render_table(out, src_lines, i, j - 1, width, lbl, pal);
                }
                int cb_end = (out->lines_len > 0) ? (int)(out->lines_len - 1) : cb_start;
                doc_add_code_block(out, cb_start, cb_end, &cb_raw);
                buf_free(&cb_raw);
                i = j;
                continue;
            }
        }
        if (*p == '#') {
            int lvl = 0;
            while (p[lvl] == '#' && lvl < 6) lvl++;
            if (p[lvl] == ' ' || p[lvl] == '\0') {
                const char *txt = p + lvl;
                while (*txt == ' ') txt++;
                size_t tlen = strlen(txt);
                while (tlen > 0 && (txt[tlen - 1] == ' ' || txt[tlen - 1] == '#')) tlen--;
                if (out->lines_len > 0 && lvl > 1 &&
                    !is_blank_line(out->lines[out->lines_len - 1].utf8)) {
                    doc_add_line(out, "", 0);
                }
                StyledText st = { 0 };
                parse_inline(txt, tlen, ST_PLAIN, lbl, &st);
                uint8_t ha = heads[lvl - 1];
                int hline = (int)out->lines_len;
                doc_add_anchor(out, st.text.data ? st.text.data : "", st.text.len, lvl, hline);
                g_cur_head_ck = CK_H1 + (lvl - 1);
                emit_wrapped_styled(out, &st, width, " ", " ",
                                    ST_PLAIN, pal, ha, 0, 0, 0);
                g_cur_head_ck = CK_NONE;
st_free(&st);
                i++;
                continue;
            }
        }
        if (strncasecmp(p, "<img", 4) == 0 &&
            (p[4] == '\0' || isspace((unsigned char)p[4]) || p[4] == '/' || p[4] == '>')) {
            Buf tag = { 0 };
            char q = 0;
            int closed = 0;
            size_t j = i;
            while (j < src_count && !closed) {
                const char *x = src_lines[j];
                while (*x == ' ' || *x == '\t') x++;
                if (tag.len > 0) buf_putc(&tag, ' ');
                for (size_t k = 0; x[k] != '\0'; k++) {
                    char ch = x[k];
                    buf_putc(&tag, ch);
                    if (q) {
                        if (ch == q) q = 0;
                    } else if (ch == '"' || ch == '\'') {
                        q = ch;
                    } else if (ch == '>') {
                        closed = 1;
                        if (x[k + 1] != '\0') {
                            buf_putc(&tag, ' ');
                            buf_puts(&tag, x + k + 1);
                        }
                        break;
                    }
                }
                j++;
            }
            if (closed) {
                StyledText st = { 0 };
                parse_inline(tag.data ? tag.data : "", tag.len, ST_PLAIN, lbl, &st);
                emit_wrapped_styled(out, &st, width, "", "", ST_PLAIN, pal, 0, 0, 0, 0);
                st_free(&st);
                buf_free(&tag);
                i = j;
                continue;
            }
            buf_free(&tag);
        }
        if (strncasecmp(p, "<img", 4) == 0 &&
            (p[4] == '\0' || isspace((unsigned char)p[4]) || p[4] == '/' || p[4] == '>')) {
            Buf tag = { 0 };
            char q = 0;
            int closed = 0;
            size_t j = i;
            while (j < src_count && !closed) {
                const char *x = src_lines[j];
                while (*x == ' ' || *x == '\t') x++;
                if (tag.len > 0) buf_putc(&tag, ' ');
                for (size_t k = 0; x[k] != '\0'; k++) {
                    char ch = x[k];
                    buf_putc(&tag, ch);
                    if (q) {
                        if (ch == q) q = 0;
                    } else if (ch == '"' || ch == '\'') {
                        q = ch;
                    } else if (ch == '>') {
                        closed = 1;
                        if (x[k + 1] != '\0') {
                            buf_putc(&tag, ' ');
                            buf_puts(&tag, x + k + 1);
                        }
                        break;
                    }
                }
                j++;
            }
            if (closed) {
                StyledText st = { 0 };
                parse_inline(tag.data ? tag.data : "", tag.len, ST_PLAIN, lbl, &st);
                emit_wrapped_styled(out, &st, width, "", "", ST_PLAIN, pal, 0, 0, 0, 0);
                st_free(&st);
                buf_free(&tag);
                i = j;
                continue;
            }
            buf_free(&tag);
        }
        {
            size_t tag_len = 0;
            if (match_html_tag(p, "ul", &tag_len)) {
                if (html_list_depth < 16) {
                    html_list_ordered[html_list_depth] = 0;
                    html_list_num[html_list_depth] = 0;
                    html_list_depth++;
                }
                const char *rest = p + tag_len;
                while (*rest == ' ' || *rest == 0x09) rest++;
                if (*rest == 0) {
                    i++;
                    continue;
                }
                p = rest;
            } else if (match_html_tag(p, "ol", &tag_len)) {
                if (html_list_depth < 16) {
                    html_list_ordered[html_list_depth] = 1;
                    html_list_num[html_list_depth] = parse_ol_start(p, tag_len);
                    html_list_depth++;
                }
                const char *rest = p + tag_len;
                while (*rest == ' ' || *rest == 0x09) rest++;
                if (*rest == 0) {
                    i++;
                    continue;
                }
                p = rest;
            } else if (match_html_tag(p, "/ul", &tag_len) ||
                       match_html_tag(p, "/ol", &tag_len)) {
                if (html_list_depth > 0) html_list_depth--;
                i++;
                continue;
            }
            if (match_html_tag(p, "li", &tag_len)) {
                Buf item = { 0 };
                buf_puts(&item, p + tag_len);
                int closed = (strstr(p + tag_len, "</li>") != NULL ||
                              strstr(p + tag_len, "</LI>") != NULL);
                size_t j = i + 1;
                while (!closed && j < src_count) {
                    const char *nx = src_lines[j];
                    while (*nx == ' ' || *nx == 0x09) nx++;
                    size_t dummy = 0;
                    if (match_html_tag(nx, "li", &dummy) ||
                        match_html_tag(nx, "ul", &dummy) ||
                        match_html_tag(nx, "ol", &dummy) ||
                        match_html_tag(nx, "/ul", &dummy) ||
                        match_html_tag(nx, "/ol", &dummy) ||
                        match_html_tag(nx, "/li", &dummy)) {
                        if (match_html_tag(nx, "/li", &dummy)) j++;
                        break;
                    }
                    if (*nx) {
                        if (item.len > 0) buf_putc(&item, ' ');
                        buf_puts(&item, nx);
                        if (strstr(nx, "</li>") != NULL || strstr(nx, "</LI>") != NULL) {
                            closed = 1;
                        }
                    }
                    j++;
                }
                if (item.data) {
                    item.len = strip_closing_li(item.data, item.len);
                }
                int lvl = (html_list_depth > 0) ? (html_list_depth - 1) : ((int)(p - l) / 2);
                int pad = lvl * 2;
                if (pad > 24) pad = 24;
                char first[48], cont[48];
                memset(first, ' ', (size_t)pad);
                int mlen = 2;
                if (html_list_depth > 0 && html_list_ordered[lvl]) {
                    int n = html_list_num[lvl]++;
                    mlen = snprintf(first + pad, sizeof(first) - (size_t)pad, "%d. ", n);
                    if (mlen < 0) mlen = 0;
                    if (pad + mlen >= (int)sizeof(first)) mlen = (int)sizeof(first) - pad - 1;
                } else {
                    static const char *const BULLETS[3] = { "• ", "◦ ", "▪ " };
                    const char *b = BULLETS[lvl % 3];
                    snprintf(first + pad, sizeof(first) - (size_t)pad, "%s", b);
                }
                int cpad = pad + mlen;
                if (cpad >= (int)sizeof(cont)) cpad = (int)sizeof(cont) - 1;
                memset(cont, ' ', (size_t)cpad);
                cont[cpad] = 0;
                StyledText st = { 0 };
                parse_inline(item.data ? item.data : "", item.len, ST_PLAIN, lbl, &st);
                emit_wrapped_styled(out, &st, width, first, cont, ST_TASK, pal, 0, 0, 0, 0);
                st_free(&st);
                buf_free(&item);
                i = j;
                continue;
            }
            if (match_html_tag(p, "/li", &tag_len)) {
                i++;
                continue;
            }
        }
        {
            const char *fk = NULL, *ft = NULL;
            size_t fkl = 0;
            if (parse_footnote_def(l, &fk, &fkl, &ft)) { i++; continue; }
        }
        {
            int qd = 0;
            const char *qr = NULL;
            if (parse_quote_prefix(l, &qd, &qr)) {
                const char *aa = NULL;
                int ak = detect_alert_kind(qr, &aa);
                if (ak > 0) { active_alert = ak; qr = aa; }
                int ud = (qd > 8) ? 8 : qd;
                char qpref[64] = { 0 };
                for (int d = 0; d < ud; d++) {
                    size_t cur = strlen(qpref);
                    if (cur + 5 < sizeof(qpref)) memcpy(qpref + cur, "▌ ", 5);
                }
                uint16_t bst = (active_alert > 0) ? (uint16_t)(ST_RAW | pal->alert[active_alert - 1]) : ST_LINK;
                uint16_t tst = (active_alert > 0) ? ST_PLAIN : ST_DIM;
                StyledText st = { 0 };
                if (ak > 0) {
                    static const char *const NM[5] = { "NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION" };
                    st_append_cstr(&st, NM[ak - 1], bst);
                    if (*qr) st_append_cstr(&st, ": ", tst);
                }
                if (*qr) parse_inline(qr, strlen(qr), tst, lbl, &st);
                emit_wrapped_styled(out, &st, width, qpref, qpref, bst, pal, 0, 0, 0, 0);
                st_free(&st); i++; continue;
            }
            active_alert = 0;
        }
        if (is_hr_line(l)) {
            Buf hr = { 0 };
            buf_put_rep(&hr, "─", width);
            doc_add_line(out, hr.data ? hr.data : "", hr.len);
            buf_free(&hr);
            i++;
            continue;
        }
        if (*p == '>') {
            const char *q = p + 1;
            if (*q == ' ') q++;
            int matched_alert = -1;
            for (int a = 0; a < 5; a++) {
                size_t klen = strlen(ALERT_KEYS[a]);
                if (q[0] == '[' && q[1] == '!' &&
                    strncasecmp(q + 2, ALERT_KEYS[a], klen) == 0 && q[2 + klen] == ']') {
                    matched_alert = a;
                    break;
                }
            }
            if (matched_alert >= 0) {
                StyledText at = { 0 };
                st_append_cstr(&at, "▌ ", ST_PLAIN);
                st_append_cstr(&at, lbl->alert[matched_alert],
                               (uint16_t)(ST_RAW | pal->alert[matched_alert]));
                doc_add_styled(out, &at, pal, 0, 0, 0, 0);
                st_free(&at);
                i++;
                continue;
            }
            StyledText st = { 0 };
            parse_inline(q, strlen(q), ST_PLAIN, lbl, &st);
            emit_wrapped_styled(out, &st, width, "▌ ", "▌ ", ST_PLAIN, pal, 0, 0, 0, 0);
            st_free(&st);
            i++;
            continue;
        }
        int ind = (int)(p - l);
        {
            const char *rk = NULL, *ru = NULL;
            size_t rkl = 0, rul = 0;
            if (parse_ref_def(l, &rk, &rkl, &ru, &rul)) {
                i++;
                continue;
            }
        }
        size_t olen = 0;
        if (ind <= 12 && parse_ordered_marker(p, &olen)) {
            char first[48], cont[48];
            int nsp = ind + (int)olen;
            if (nsp > (int)sizeof(cont) - 1) nsp = (int)sizeof(cont) - 1;
            memset(cont, ' ', (size_t)nsp);
            cont[nsp] = 0;
            snprintf(first, sizeof(first), "%.*s%.*s", ind, l, (int)olen, p);
            StyledText st = { 0 };
            parse_inline(p + olen, strlen(p + olen), ST_PLAIN, lbl, &st);
            emit_wrapped_styled(out, &st, width, first, cont, ST_TASK, pal, 0, 0, 0, 0);
            st_free(&st);
            i++;
            continue;
        }

        if (ind <= 12 && (*p == '-' || *p == '*' || *p == '+') && p[1] == ' ') {
            const char *rest = p + 2;
            char first[32], cont[32];
            int depth = (ind / 2) % 3;
            int nsp = ind + 2;
            if (nsp > (int)sizeof(cont) - 1) nsp = (int)sizeof(cont) - 1;
            memset(cont, ' ', (size_t)nsp);
            cont[nsp] = '\0';
            snprintf(first, sizeof(first), "%.*s%s ", ind, l, BULLETS[depth]);

            StyledText st = { 0 };
            uint16_t base_st = ST_PLAIN;
            if (rest[0] == '[' && (rest[1] == ' ' || rest[1] == 'x' || rest[1] == 'X') &&
                rest[2] == ']' && rest[3] == ' ') {
                int done = (rest[1] != ' ');
                st_append_cstr(&st, done ? "☑ " : "☐ ", done ? ST_DONE : ST_TASK);
                if (done) base_st = ST_STRIKE;
                rest += 4;
            }
            parse_inline(rest, strlen(rest), base_st, lbl, &st);
            emit_wrapped_styled(out, &st, width, first, cont, ST_PLAIN, pal, 0, 0, 0, 0);
            st_free(&st);
            i++;
            continue;
        }
        Buf para = { 0 };
        while (i < src_count && !is_blank_line(src_lines[i])) {
            const char *x = src_lines[i];
            const char *t = x;
            while (*t == ' ') t++;
            size_t oml = 0;
            const char *rk2 = NULL, *ru2 = NULL;
            size_t rkl2 = 0, rul2 = 0;
            if (para.len > 0 &&
                (*t == '#' || *t == '>' || *t == '|' || is_hr_line(x) ||
                 fence_len(x, &fch) > 0 || parse_ordered_marker(t, &oml) ||
                 parse_ref_def(x, &rk2, &rkl2, &ru2, &rul2) ||
                 ((*t == '-' || *t == '*' || *t == '+') && t[1] == ' '))) {
                break;
            }
            int hard_br = has_hard_break(x);
            size_t tlen = strlen(t);
            if (hard_br && tlen > 0 && t[tlen - 1] == 0x5C) {
                tlen--;
            } else {
                while (tlen > 0 && t[tlen - 1] == ' ') tlen--;
            }
            if (para.len > 0) buf_putc(&para, ' ');
            if (tlen > 0) buf_put(&para, t, tlen);
            i++;
            if (hard_br) {
                StyledText st = { 0 };
                parse_inline(para.data ? para.data : "", para.len, ST_PLAIN, lbl, &st);
                emit_wrapped_styled(out, &st, width, "", "", ST_PLAIN, pal, 0, 0, 0, 0);
                st_free(&st);
                para.len = 0;
                if (para.data) para.data[0] = 0;
            }
        }
        StyledText st = { 0 };
        parse_inline(para.data ? para.data : "", para.len, ST_PLAIN, lbl, &st);
        emit_wrapped_styled(out, &st, width, "", "", ST_PLAIN, pal, 0, 0, 0, 0);
        st_free(&st);
        buf_free(&para);
    }

    int has_fn = 0;
    for (size_t ni = 0; ni < g_notes_len; ni++) if (g_notes[ni].num > 0) has_fn = 1;
    if (has_fn) {
        doc_add_line(out, "", 0);
        Buf hr = { 0 };
        buf_put_rep(&hr, "─", width);
        MdLine *hl = doc_add_line(out, hr.data ? hr.data : "", hr.len);
        if (hl && width > 0) line_push_span(hl, 0, width - 1, pal->frame);
        buf_free(&hr);
        for (int w = 1; w < g_notes_next; w++) {
            for (size_t ni = 0; ni < g_notes_len; ni++) {
                if (g_notes[ni].num != w) continue;
                char pf[24], ct[24];
                snprintf(pf, sizeof(pf), "[%d] ", w);
                size_t pl = strlen(pf);
                memset(ct, ' ', pl); ct[pl] = 0;
                StyledText st = { 0 };
                parse_inline(g_notes[ni].text, strlen(g_notes[ni].text), ST_DIM, lbl, &st);
                emit_wrapped_styled(out, &st, width, pf, ct, ST_TASK, pal, 0, 0, 0, 0);
                st_free(&st);
            }
        }
    }
    footnotes_clear();
    refs_clear();
    if (out->lines_len > 0) {
        out->painted = calloc(out->lines_len, 1);
    }
    return 0;
}

void md_doc_free(MdDoc *doc) {
    if (!doc) return;
    for (size_t i = 0; i < doc->lines_len; i++) {
        free(doc->lines[i].utf8);
        free(doc->lines[i].spans);
    }
    for (size_t i = 0; i < doc->anchors_len; i++) {
        free(doc->anchors[i].slug);
        free(doc->anchors[i].title);
    }
    free(doc->anchors);
    for (size_t i = 0; i < doc->code_blocks_len; i++) free(doc->code_blocks[i].text);
    free(doc->code_blocks);
    free(doc->lines);
    free(doc->painted);
    memset(doc, 0, sizeof(*doc));
}
