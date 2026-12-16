#ifndef MD_RENDER_H
#define MD_RENDER_H

#include <stddef.h>
#include <stdint.h>

typedef struct MdSpan {
    int start;       /* 0-based индекс символа в строке wchar_t */
    int end;         /* включительно */
    uint8_t attr;    /* консольный атрибут: (bg << 4) | fg */
    uint32_t fg_rgb; /* прямой цвет текста 0x00RRGGBB */
    uint32_t bg_rgb; /* прямой цвет фона 0x00RRGGBB */
} MdSpan;

typedef struct MdLine {
    char *utf8;
    MdSpan *spans;
    size_t spans_len;
    size_t spans_cap;
} MdLine;

typedef struct MdAnchor {
    char *slug;
    char *title;
    int level;
    int line;
} MdAnchor;

typedef struct MdCodeBlock {
    int start_line;
    int end_line;
    char *text;
} MdCodeBlock;

typedef struct MdDoc {
    MdLine *lines;
    size_t lines_len;
    size_t lines_cap;
    MdAnchor *anchors;
    size_t anchors_len;
    MdCodeBlock *code_blocks;
    size_t code_blocks_len;
    unsigned char *painted;
} MdDoc;

typedef enum MdLang {
    MD_LANG_EN = 0,
    MD_LANG_RU,
    MD_LANG_PL
} MdLang;

typedef enum MdTheme {
    MD_THEME_BLUE = 0,
    MD_THEME_BLACK,
    MD_THEME_WHITE
} MdTheme;

extern unsigned char g_md_fg_rgb[16][3];
extern unsigned char g_md_bg_rgb[16][3];

extern uint32_t g_md_hover_fg;
extern uint32_t g_md_hover_bg;
extern uint32_t g_md_hover_url_fg;
extern uint32_t g_md_hover_url_bg;
extern uint32_t g_md_fold_fg;
extern uint32_t g_md_fold_bg;
extern int g_md_right_margin;

void md_reload_config(void);
void md_set_folded_blocks(const unsigned char *flags, size_t count);

MdLang md_detect_lang(void);
MdTheme md_detect_theme(void);

int md_render_doc(const char *const *src_lines,
                  size_t src_count,
                  int width,
                  MdLang lang,
                  MdTheme theme,
                  MdDoc *out);

void md_doc_free(MdDoc *doc);

#endif
