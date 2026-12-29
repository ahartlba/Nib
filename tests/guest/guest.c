// A plugin that uses everything, and breaks every rule when it is told to. Build it with ./build.sh; guest.wasm is part
// of the repository, because not every machine that runs the tests can build it.
#include "../../sdk/nib_plugin.h"
static char b[4096];
static uint32_t n;
static void add(const char* s) { while (*s && n < sizeof b) b[n++] = *s++; }
static void number(int32_t v) { char d[12]; int k = 0; if (v < 0) { add("-"); v = -v; } do d[k++] = (char)('0' + v % 10); while (v /= 10); while (k && n < sizeof b) b[n++] = d[--k]; }
static void value(const char* name, int32_t v) { add(name); add("="); number(v); add(" "); }
static void say(void) { nib_toast(b, n, 0); n = 0; }
static uint32_t size(const char* s) { uint32_t k = 0; while (s[k]) k++; return k; }
static int32_t readIt(const char* folder, uint32_t f, const char* name) {
    char path[1024], out[64];
    for (uint32_t i = 0; i < f; i++) path[i] = folder[i];
    uint32_t k = size(name);
    for (uint32_t i = 0; i < k; i++) path[f + i] = name[i];
    return nib_read(path, f + k, out, sizeof out);
}
static volatile int32_t sink;
static int32_t deep(int32_t x) { return sink == x ? 0 : deep(x + 1) * 3 + sink; }

NIB_PLUGIN(guest) {
    (void)text;
    if (e->kind == NIB_START) nib_toast("start", 5, 0);
    if (e->kind == NIB_DOC_CHANGE) { value("change", e->range.start.line); value("new", e->range.end.line - e->range.start.line); value("was", e->a); value("revision", e->revision); say(); }
    if (e->kind == NIB_TIMER) nib_toast("timer", 5, 0);
    if (e->kind == NIB_PICK) { value("pick", e->id); value("item", e->a); say(); }
    if (e->kind == NIB_GRAPH) value("graph", e->id);
    if (e->kind == NIB_SIDES) value("sides", e->id);
    if (e->kind == NIB_GRAPH || e->kind == NIB_SIDES) { value("part", e->a); n += nib_said(b + n, 100); say(); }
    if (e->kind != NIB_COMMAND) return 0;
    switch (e->id) {
        case 0: {  // reading
            NibToken t[64];
            value("lines", nib_lines(e->doc));
            value("front", nib_front() == e->doc);
            value("revision", nib_revision(e->doc) == e->revision);
            value("tokens", (int32_t)nib_tokens(e->doc, 0, 100, t, 64));
            value("kind", t[0].kind);
            value("needs", (int32_t)nib_text(e->doc, 0, 100, b, 0));
            nib_store("k", 1, "kept", 4);
            value("stored", (int32_t)nib_stored("k", 1, 0, 0));
            char f[1000];
            uint32_t k = nib_info(0, NIB_INFO_FOLDER, f, sizeof f);
            value("in", readIt(f, k, "/in.txt"));
            value("out", readIt(f, k, "/../out.txt"));
            add("setting=");
            n += nib_setting("guest.size", 10, b + n, sizeof b - n);
            say();
            nib_timer(5);
            NibItem items[] = {{{0, 3}, {3, 1}, {0, 0}}, {{4, 3}, {90, 5}, {0, 0}}};
            nib_pick(7, "Which", 5, items, 2, "one1two", 7);
            NibMark m[] = {{{{0, 0}, {0, 3}}, NIB_MARK_BACK, NIB_ERROR, {0, 0}}, {{{0, 0}, {2147483647, 2147483647}}, NIB_MARK_UNDERLINE, NIB_TEXT, {0, 0}}};
            nib_marks(e->doc, e->revision, 0, 0, 2147483647, m, 2, "", 0);
            break;
        }
        case 1: {  // changing
            NibEdit x = {{{0, 0}, {0, 1}}, {0, 4}};
            nib_edit(e->doc, e->revision, &x, 1, "N\xff""e!", 4);
            nib_option(e->doc, NIB_OPT_TAB_SIZE, 7);
            nib_select(e->doc, (NibRange){{1, 0}, {1, 2}});
            nib_command("nib.allowed", 11);
            nib_command("workbench.action.quit", 21);
            nib_command("guest.read", 10);
            nib_open("/etc/hosts", 10);
            break;
        }
        case 2: for (;;) sink++;
        case 3: nib_text(e->doc, 0, 1, (char*)0xfffffff0u, 1000); nib_toast("still here", 10, 0); break;
        case 4: nib_marks(e->doc, 0, 0, 0, 1, (const NibMark*)(b + 1), 1, "", 0); nib_toast("still here", 10, 0); break;
        case 5: for (;;) nib_toast("a", 1, 0);
        case 6: {  // memory
            int32_t pages = 0;
            while (__builtin_wasm_memory_grow(0, 256) != (unsigned long)-1) pages += 256;
            value("MB", pages / 16);
            say();
            break;
        }
        case 7: __builtin_trap();
        case 8: sink = -1; sink = deep(1); break;
        case 9: *(volatile int*)0xfffffff0u = 1; nib_toast("still here", 10, 0); break;
        case 10: for (int i = 0; i < 3000; i++) nib_timer(100000); nib_toast("still here", 10, 0); break;
        case 11: { static char big[9 << 20]; nib_store("big", 3, big, sizeof big); nib_toast("still here", 10, 0); break; }
        case 12: {  // a graph and two sides, with places that do not exist among them
            static const char t[] = "onetwomain";
            NibPoint p[] = {{{0, 3}, {0, 3}, {0, 0}, {0, 0}, {0, 0}, 0, 1, NIB_POINT_HERE}, {{3, 3}, {3, 3}, {0, 0}, {0, 0}, {900, 9}, 1, 2, NIB_POINT_GO}};
            NibLine l[] = {{0, 0, 1, 1}, {7, 0, 0, 1}, {1, -4, 0, 1}};
            NibName m[] = {{0, NIB_NAME_BRANCH, 1, {0, 3}, {6, 4}}, {-1, NIB_NAME_TAG, 0, {0, 3}, {6, 4}}, {9, 99, 0, {0, 3}, {6, 4}}};
            nib_graph("Tree", 4, p, 2, l, 3, m, 3, t, 10, NIB_GRAPH_OPEN);
            NibPart b1 = {0};
            b1.kind = NIB_PART_BUTTON; b1.id = 5; b1.text = (NibText){0, 3};
            nib_about(1, &b1, 1, t, 10);
            NibSide r[] = {{1, 0, 0, 1, {0, 3}, {0, 0}}, {2, 1, 40, 0, {3, 3}, {3, 3}}};
            NibBlock k[] = {{-3, NIB_BLOCK_OPEN}};
            nib_sides(e->doc, "Mine\nTheirs", 11, r, 2, k, 1, t, 10);
            break;
        }
    }
    return 0;
}
