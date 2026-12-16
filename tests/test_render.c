#define _XOPEN_SOURCE 700
#include "md_render.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int find_line_substr(const MdDoc *doc, const char *needle) {
    for (size_t i = 0; i < doc->lines_len; i++) {
        if (doc->lines[i].utf8 && strstr(doc->lines[i].utf8, needle) != NULL) {
            return (int)i;
        }
    }
    return -1;
}

static void test_markdown_blocks_and_inline(void) {
    static const char *const SRC[] = {
        "# Title **bold**",
        "## Sub",
        "",
        "1. First item",
        "2) Second item",
        "",
        "See <https://example.org> and [ref link][r1].",
        "[r1]: https://example.com",
        "",
        "<img",
        "  src=\"shot.png\"",
        "  alt=\"Preview shot\"",
        "/>",
        "",
        "| ColA | ColB |",
        "| --- | --- |",
        "| val1 | val2 |",
        "",
        "```bash",
        "# comment",
        "echo --flag \"$HOME\"",
        "```",
    };

    MdDoc doc = { 0 };
    int rc = md_render_doc(SRC, sizeof(SRC) / sizeof(SRC[0]), 72,
                           MD_LANG_RU, MD_THEME_BLUE, &doc);
    assert(rc == 0);
    assert(doc.lines_len > 0);

    int h1 = find_line_substr(&doc, "Title bold");
    assert(h1 >= 0);
    assert(doc.lines[h1].spans_len >= 1);
    uint32_t h1_bg = doc.lines[h1].spans[0].bg_rgb;
    for (size_t s = 0; s < doc.lines[h1].spans_len; s++) {
        assert(doc.lines[h1].spans[s].bg_rgb == h1_bg);
    }

    assert(find_line_substr(&doc, "1. First item") >= 0);
    assert(find_line_substr(&doc, "2) Second item") >= 0);
    assert(find_line_substr(&doc, "https://example.org") >= 0);
    assert(find_line_substr(&doc, "ref link (https://example.com)") >= 0);
    assert(find_line_substr(&doc, "[r1]:") < 0);
    assert(find_line_substr(&doc, "Preview shot") >= 0);
    assert(find_line_substr(&doc, "ColA") >= 0);

    int bash_ln = find_line_substr(&doc, "echo --flag");
    assert(bash_ln >= 0);
    assert(doc.lines[bash_ln].spans_len >= 3);

    md_doc_free(&doc);
}

static void test_independent_rgb_config(void) {
    char tmpl[] = "/tmp/mdview-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    char far_dir[256], conf_path[300];
    snprintf(far_dir, sizeof(far_dir), "%s/far2l", dir);
    snprintf(conf_path, sizeof(conf_path), "%s/mdview.conf", far_dir);
    assert(mkdir(far_dir, 0700) == 0);

    FILE *fp = fopen(conf_path, "wb");
    assert(fp != NULL);
    fputs("h1 = #112233 #445566\nstrong = #AABBCC\n", fp);
    fclose(fp);

    assert(setenv("XDG_CONFIG_HOME", dir, 1) == 0);

    static const char *const SRC[] = {
        "# Head **Strong**",
    };
    MdDoc doc = { 0 };
    assert(md_render_doc(SRC, 1, 60, MD_LANG_EN, MD_THEME_BLUE, &doc) == 0);
    assert(doc.lines_len == 1);

    int saw_h1_fg = 0, saw_strong_fg = 0;
    for (size_t s = 0; s < doc.lines[0].spans_len; s++) {
        assert(doc.lines[0].spans[s].bg_rgb == 0x445566);
        if (doc.lines[0].spans[s].fg_rgb == 0x112233) saw_h1_fg = 1;
        if (doc.lines[0].spans[s].fg_rgb == 0xAABBCC) saw_strong_fg = 1;
    }
    assert(saw_h1_fg && saw_strong_fg);

    md_doc_free(&doc);
    remove(conf_path);
    rmdir(far_dir);
    rmdir(dir);
}

static void test_html_lists(void) {
    static const char *const SRC[] = {
        "<ul>",
        "  <li>Alpha</li>",
        "  <li>Beta",
        "    continued</li>",
        "  <ol start=\"5\">",
        "    <li>Fifth</li>",
        "    <li>Sixth</li>",
        "  </ol>",
        "</ul>",
    };
    MdDoc doc = { 0 };
    assert(md_render_doc(SRC, sizeof(SRC) / sizeof(SRC[0]), 72,
                         MD_LANG_EN, MD_THEME_BLUE, &doc) == 0);
    assert(find_line_substr(&doc, "• Alpha") >= 0);
    assert(find_line_substr(&doc, "• Beta continued") >= 0);
    assert(find_line_substr(&doc, "5. Fifth") >= 0);
    assert(find_line_substr(&doc, "6. Sixth") >= 0);
    md_doc_free(&doc);
}

static void test_footnotes_quotes_and_diff_xml(void) {
    static const char *const SRC[] = {
        "Paragraph with note[^n1].",
        "[^n1]: Footnote body text",
        "",
        "> > Nested quote line",
        "",
        "> [!WARNING]",
        "> Second alert line",
        "",
        "```diff",
        "@@ -1,2 +1,2 @@",
        "-old line",
        "+new line",
        "```",
        "",
        "```xml",
        "<tag attr=\"val\">text</tag>",
        "```",
    };
    MdDoc doc = { 0 };
    assert(md_render_doc(SRC, sizeof(SRC) / sizeof(SRC[0]), 72,
                         MD_LANG_EN, MD_THEME_BLUE, &doc) == 0);
    assert(find_line_substr(&doc, "Paragraph with note[1].") >= 0);
    assert(find_line_substr(&doc, "[1] Footnote body text") >= 0);
    assert(find_line_substr(&doc, "[^n1]:") < 0);
    assert(find_line_substr(&doc, "▌ ▌ Nested quote line") >= 0);
    assert(find_line_substr(&doc, "WARNING") >= 0);
    assert(find_line_substr(&doc, "Second alert line") >= 0);

    int add_ln = find_line_substr(&doc, "+new line");
    int del_ln = find_line_substr(&doc, "-old line");
    assert(add_ln >= 0 && del_ln >= 0);
    assert(doc.lines[add_ln].spans[0].fg_rgb != doc.lines[del_ln].spans[0].fg_rgb);

    int xml_ln = find_line_substr(&doc, "<tag attr=");
    assert(xml_ln >= 0 && doc.lines[xml_ln].spans_len >= 4);
    md_doc_free(&doc);
}

static void test_code_block_folding(void) {
    static const char *const SRC[] = {
        "```bash",
        "echo one",
        "echo two",
        "```",
    };
    unsigned char flags[1] = { 1 };
    md_set_folded_blocks(flags, 1);
    MdDoc doc = { 0 };
    assert(md_render_doc(SRC, sizeof(SRC) / sizeof(SRC[0]), 72,
                         MD_LANG_RU, MD_THEME_BLUE, &doc) == 0);
    md_set_folded_blocks(NULL, 0);
    int fln = find_line_substr(&doc, "[СВЁРНУТО]");
    assert(fln >= 0);
    assert(find_line_substr(&doc, "echo one") < 0);
    assert(doc.lines[fln].spans[0].bg_rgb == 0xD7AF00);
    assert(doc.code_blocks_len == 1);
    assert(strstr(doc.code_blocks[0].text, "echo two") != NULL);
    md_doc_free(&doc);
}

static void test_hard_breaks(void) {
    static const char *const SRC[] = {
        "First line  ",
        "Second line\\",
        "Third line\\\\",
        "Joined fourth",
    };
    MdDoc doc = { 0 };
    assert(md_render_doc(SRC, sizeof(SRC) / sizeof(SRC[0]), 72,
                         MD_LANG_EN, MD_THEME_BLUE, &doc) == 0);
    assert(doc.lines_len == 3);
    assert(strcmp(doc.lines[0].utf8, "First line") == 0);
    assert(strcmp(doc.lines[1].utf8, "Second line") == 0);
    assert(find_line_substr(&doc, "Third line") == 2);
    assert(find_line_substr(&doc, "Joined fourth") == 2);
    md_doc_free(&doc);
}

int main(void) {
    test_markdown_blocks_and_inline();
    test_independent_rgb_config();
    test_html_lists();
    test_footnotes_quotes_and_diff_xml();
    test_code_block_folding();
    test_hard_breaks();
    puts("mdview render tests: OK");
    return 0;
}
