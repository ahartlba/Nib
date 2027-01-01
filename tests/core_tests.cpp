#include <algorithm>
#include <set>
#include <cmath>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#ifdef __APPLE__
#include <sys/stat.h>
#endif
#include "inbox.h"
#include "config.h"
#include "editor.h"
#include "lisplint.h"
#include "lsp.h"
#include "snippet.h"
#include "formula.h"
#include "git.h"
#include "graph.h"
#include "grid.h"
#include "html.h"
#include "plugins.h"
#include "project.h"
#include "programs.h"
#include "python.h"
#include "remote.h"
#include "devbox.h"
#include "wire.h"
#include "system.h"
#include "terminal.h"
#include "unsaved.h"
#include "texlint.h"
#include "texpreview.h"
#include "text.h"
#include "tools.h"

static int fails = 0, checks = 0;
#define CHECK(c) (checks++, (c) ? void() : (fails++, void(printf("%s:%d FAILED %s\n", __FILE__, __LINE__, #c))))
template <class A, class B> void eq(const A& a, const B& b, int line) {
    checks++;
    if (a == b) return;
    fails++;
    printf("line %d FAILED\n  got:  [%s]\n  want: [%s]\n", line, std::string(a).c_str(), std::string(b).c_str());
}
#define EQ(a, b) eq(std::string(a), std::string(b), __LINE__)
static void same(long long a, long long b, int line) { checks++; if (a != b) { fails++; printf("line %d FAILED: got %lld, want %lld\n", line, a, b); } }
#define SAME(a, b) same((long long)(a), (long long)(b), __LINE__)

static std::mutex qm;
static std::deque<std::function<void()>> queue;
template <class F> bool pump(F done, int ms) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::function<void()> f;
        { std::lock_guard l(qm); if (!queue.empty()) { f = std::move(queue.front()); queue.pop_front(); } }
        if (f) f(); else std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}
static double msSince(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }

// An editor built from text where '|' marks cursors.
struct Ed {
    std::unique_ptr<Editor> e;
    Ed(const std::string& marked, const char* lang = "cpp") {
        std::string t; std::vector<Cursor> cs; Pos p;
        for (char c : marked) {
            if (c == '|') { cs.push_back(Cursor::at(p)); continue; }
            t += c;
            if (c == '\n') p = {p.line + 1, 0}; else p.col++;
        }
        auto d = std::make_shared<Document>();
        d->setText(t);
        d->lang = langById(lang);
        e = std::make_unique<Editor>(d);
        if (!cs.empty()) e->cursors = cs;
        if (std::string(lang) == "commonlisp") e->opt.tabSize = 2;
    }
    Editor* operator->() { return e.get(); }
    std::string show() {
        std::string out;
        for (int l = 0; l < e->doc->lineCount(); l++) {
            if (l) out += '\n';
            auto& s = e->doc->line(l);
            for (int c = 0; c <= (int)s.size(); c++) {
                for (auto& k : e->cursors) { if (k.hasSelection() && k.anchor == Pos{l, c}) out += '^'; if (k.head == Pos{l, c}) out += '|'; }
                if (c < (int)s.size()) out += s[c];
            }
        }
        return out;
    }
};

static void testJson() {
    std::string err;
    Json j = Json::parse("// hi\n{ \"a\": [1, 2.5, true, null,], /* x */ \"b\": \"q\\u00e4\\ud83d\\ude00\\n\", }", &err);
    EQ(err, "");
    CHECK(j["a"].a.size() == 4 && j["a"].a[1].n == 2.5);
    EQ(j["b"].s, "qä😀\n");
    EQ(Json::parse(j.dump()).dump(), j.dump());
    EQ(Json::parse(j.dump(2)).dump(), j.dump());
    for (const char* bad : {"{", "{\"a\" 1}", "[1 2]", "\"abc", "tru", "{\"a\":1} x", ""}) { Json::parse(bad, &err); CHECK(!err.empty()); }
    Json::parse("{\n\n \"a\": }", &err);
    CHECK(startsWith(err, "line 3"));
    Json::parse(std::string(100000, '['), &err);
    CHECK(!err.empty());
}
static void testText() {
    std::string s = "aé漢👨‍👩‍👧e\u0301x";
    std::vector<size_t> b;
    for (size_t i = 0; i < s.size(); i = nextGrapheme(s, i)) b.push_back(i);
    CHECK(b.size() == 6);
    for (size_t i = s.size(), k = b.size(); k-- > 0;) { i = prevGrapheme(s, i); CHECK(i == b[k]); }
    CHECK(visualColumn(s, s.size(), 4) == 1 + 1 + 2 + 2 + 1 + 1);
    CHECK(visualColumn("\ta\tb", 3, 4) == 8);
    CHECK(byteFromVisual("\tab", 3.2, 4) == 1);
    CHECK(utf16Length("a😀é") == 4 && byteFromUtf16("a😀é", 3) == 5);
    std::string junk = "\xff\xc3(\xf0\x9f";
    size_t n = 0;
    for (size_t i = 0; i < junk.size(); n++) decodeUtf8(junk, i);
    CHECK(n == 5);
    int a, c;
    CHECK(fuzzyMatch("edcpp", "src/core/editor.cpp", a) && fuzzyMatch("edcpp", "src/extended/abc/p/p.txt", c) && a > c);
    CHECK(!fuzzyMatch("zzz", "abc", a));
}
static void testEditing() {
    { Ed e("int f(|"); e->type("{"); EQ(e.show(), "int f({|}"); }
    { Ed e("f|"); e->type("("); EQ(e.show(), "f(|)"); e->type(")"); EQ(e.show(), "f()|"); e->undo(); e->undo(); }
    { Ed e("f(|)"); e->backspace(Editor::Char); EQ(e.show(), "f|"); }
    { Ed e("don|"); e->type("'"); EQ(e.show(), "don'|"); }
    { Ed e("void f() {|}"); e->newline(); EQ(e.show(), "void f() {\n    |\n}"); }
    { Ed e("void f() {\n    a;\n    |"); e->type("}"); EQ(e.show(), "void f() {\n    a;\n}|"); }
    { Ed e("def f():|", "python"); e->newline(); EQ(e.show(), "def f():\n    |"); e->type("return"); e->newline(); EQ(e.show(), "def f():\n    return\n|"); }
    { Ed e("(defun f (x)|)", "commonlisp"); e->newline(); EQ(e.show(), "(defun f (x)\n  |)"); }
    { Ed e("(list a|)", "commonlisp"); e->newline(); EQ(e.show(), "(list a\n      |)"); }
    { Ed e("(let ((a 1)|))", "commonlisp"); e->newline(); EQ(e.show(), "(let ((a 1)\n      |))"); }
    { Ed e("    |x"); e->backspace(Editor::Char); EQ(e.show(), "|x"); }
    { Ed e("a|b\nc|d\ne|f"); e->type("xy"); EQ(e.show(), "axy|b\ncxy|d\nexy|f"); e->undo(); EQ(e.show(), "a|b\nc|d\ne|f"); e->redo(); EQ(e.show(), "axy|b\ncxy|d\nexy|f"); }
    { Ed e("a|b|c|"); e->newline(); EQ(e.show(), "a\n|b\n|c\n|"); }
    { Ed e("a\n|b\nc"); e->moveLines(-1); EQ(e.show(), "|b\na\nc"); e->moveLines(1); e->moveLines(1); EQ(e.show(), "a\nc\n|b"); e->moveLines(1); EQ(e.show(), "a\nc\n|b"); e->undo(); EQ(e.show(), "a\n|b\nc"); }
    { Ed e("|a\nb\n|c\nd"); e->moveLines(1); EQ(e.show(), "b\n|a\nd\n|c"); }
    { Ed e("a|\nb"); e->copyLines(1); EQ(e.show(), "a\na|\nb"); e->copyLines(-1); EQ(e.show(), "a\na|\na\nb"); }
    { Ed e("a\nb|b\nc"); e->deleteLines(); EQ(e.show(), "a\nc|"); e->deleteLines(); EQ(e.show(), "a|"); e->deleteLines(); EQ(e.show(), "|"); }
    { Ed e("  a|\n\n    b"); e->selectAll(); e->toggleComment(); EQ(e->doc->text(), "  // a\n\n  //   b"); e->toggleComment(); EQ(e->doc->text(), "  a\n\n    b"); }
    { Ed e("(a)|", "commonlisp"); e->toggleComment(); EQ(e.show(), ";; (a)|"); e->toggleComment(); EQ(e.show(), "(a)|"); }
    { Ed e("foo bar foo foo|"); e->setCursor({0, 1}); e->addNextMatch(); e->addNextMatch(); EQ(e.show(), "^foo| bar ^foo| foo"); e->type("x"); EQ(e.show(), "x| bar x| foo"); }
    { Ed e("foo foobar foo"); e->selectAllMatches(); EQ(e.show(), "^foo| foobar ^foo|"); }
    { Ed e("a (b [c|] d)"); e->expandSelection(); e->expandSelection(); EQ(e.show(), "a (b ^[c]| d)"); e->expandSelection(); EQ(e.show(), "a (^b [c] d|)"); e->shrinkSelection(); EQ(e.show(), "a (b ^[c]| d)"); }
    { Ed e("|(a \")\" b)"); e->jumpBracket(); EQ(e.show(), "(a \")\" b|)"); }
    { Ed e("fooBar_baz|"); e->move(Editor::WordPart, -1, false); EQ(e.show(), "fooBar_|baz"); e->move(Editor::Word, -1, true); EQ(e.show(), "|fooBar_^baz"); }
    { Ed e("abcdef\nx\nabcdef"); e->setCursor({0, 5}); e->move(Editor::Line, 1, false); e->move(Editor::Line, 1, false); EQ(e.show(), "abcdef\nx\nabcde|f"); }
    { Ed e("a|\nb|"); e->paste("1\n2", false); EQ(e.show(), "a1|\nb2|"); }
    { Ed e("ab\nc|d"); e->paste("zz\n", true); EQ(e.show(), "ab\nzz\nc|d"); }
    { Ed e("a  \n   b|"); e->setCursor({0, 0}); e->joinLines(); EQ(e.show(), "|a b"); }
    { Ed e("c\na\nb"); e->selectAll(); e->sortLines(false); EQ(e->doc->text(), "a\nb\nc"); }
    { Ed e("|x"); e->insertLine(true); EQ(e.show(), "|\nx"); }
    { Ed e("  a|b\nc"); e->insertLine(false); EQ(e.show(), "  ab\n  |\nc"); }
    { Ed e("x|"); e->toggleBlockComment(); EQ(e.show(), "x/* | */"); }
    { Ed e("ä漢|x"); e->backspace(Editor::Char); EQ(e.show(), "ä|x"); }
    { // undo merges typing, and splits at spaces
        Ed e("|"); for (const char* c : {"a", "b", " ", "c"}) e->type(c);
        e->undo(); EQ(e->doc->text(), "ab"); e->undo(); EQ(e->doc->text(), ""); CHECK(!e->doc->dirty());
    }
}
static void testSnippets() {
    auto show = [](const std::string& body, SnippetVars v = {}) {
        auto s = parseSnippet(body, v);
        std::string r = s.text + " |";
        for (auto& p : s.stops) r += " " + std::to_string(p.number) + ":" + s.text.substr(p.from, p.to - p.from) + "@" + std::to_string(p.from);
        return r;
    };
    EQ(show("for (${1:i} = 0; $1 < ${2:n}; $1++) $0"), "for (i = 0; i < n; i++)  | 1:i@5 1:i@12 2:n@16 1:i@19 0:@24");
    EQ(show("$1 ${1:late}"), "late late | 1:late@0 1:late@5 0:@9");
    EQ(show("a\\$1 \\} \\\\ $ $$ ${"), "a$1 } \\ $ $$ ${ | 0:@15");
    EQ(show("${1:f(${2:x}, ${3})}"), "f(x, ) | 1:f(x, )@0 2:x@2 3:@5 0:@6");
    EQ(show("${1|one,two\\,b|}!"), "one! | 1:one@0 0:@4");
    CHECK(parseSnippet("${1|one,two\\,b|}").choices[0].second == std::vector<std::string>({"one", "two,b"}));
    EQ(show("${1:$1}"), " | 1:@0 1:@0 0:@0");  // refers to itself
    EQ(show("${NAME} ${EMPTY:other ${1:x}} $NOPE", [](const std::string& n) -> std::optional<std::string> { if (n == "NAME") return "Nib"; if (n == "EMPTY") return ""; return {}; }), "Nib other x NOPE | 1:x@10 0:@16");
    EQ(show("${TM_FILENAME/(.*)/${1:/upcase}/}!", [](const std::string&) -> std::optional<std::string> { return "a.c"; }), "a.c! | 0:@4");
    EQ(show("${1:unclosed"), "${1:unclosed | 0:@12");

    auto d = Document::fromText("a.c", "  x\n  x");
    Editor e(d);
    e.opt.tabSize = 2;
    e.setCursor({0, 3});
    e.addCursor(Cursor::at({1, 3}));
    e.insertSnippet(1, "if ($1) {\n\t$2\n}$1");  // at both cursors at once
    EQ(d->text(), "  if () {\n    \n  }\n  if () {\n    \n  }");
    CHECK(e.cursors.size() == 4 && e.inSnippet());
    e.type("ab");
    e.nextStop(1);
    e.type("c;");
    EQ(d->text(), "  if (ab) {\n    c;\n  }ab\n  if (ab) {\n    c;\n  }ab");
    e.nextStop(-1);
    CHECK(e.main().hasSelection() && d->slice(e.main().range()) == "ab");
    e.type("z");
    e.nextStop(1); e.nextStop(1);
    EQ(d->text(), "  if (z) {\n    c;\n  }z\n  if (z) {\n    c;\n  }z");
    CHECK(!e.inSnippet() && e.cursors.size() == 2 && e.main().head == Pos({2, 4}));
    // Places that touch, and undo
    d = Document::fromText("a.txt", "");
    Editor f(d);
    f.insertSnippet(0, "$1$2$3.");
    for (auto* s : {"one", "two", "three"}) { f.insertRaw(s); f.nextStop(1); }
    EQ(d->text(), "onetwothree.");
    d = Document::fromText("a.txt", "keep ");
    Editor g(d);
    g.setCursor({0, 5});
    g.insertSnippet(0, "${1:a} ${2:b}");
    g.undo();
    CHECK(d->text() == "keep " && !g.inSnippet());

    std::string err;
    auto list = readSnippets(Json::parse(R"({"A": {"prefix": ["a", "aa"], "body": ["x", "y"], "description": "d"}, "B": {"prefix": "b", "body": "z", "scope": "c, python"}, "bad": 1})", &err), "cpp");
    CHECK(list.size() == 2 && list[1].prefix == "aa" && list[1].body == "x\ny" && list[0].detail == "d");
    CHECK(readSnippets(Json::parse(R"({"B": {"prefix": "b", "body": "z", "scope": "c, python"}})"), "python").size() == 1);
    // Those that come with Nib
    for (auto* l : {"c", "cpp", "python", "commonlisp", "latex"}) {
        Json j = Json::parse(readTextFile(std::string(RES "/snippets/") + l + ".json"), &err);
        CHECK(err.empty() && readSnippets(j, l).size() >= 4);
        for (auto& s : readSnippets(j, l)) CHECK(!s.prefix.empty() && parseSnippet(s.body).text.find("${") == std::string::npos);
    }
}
static void testTabOut() {
    auto tab = [](const char* from, const char* lang = "cpp") { Ed e(from, lang); e->tab(); return e.show(); };
    EQ(tab("f(\"ab|\");"), "f(\"ab\"|);"); EQ(tab("f(\"ab\"|);"), "f(\"ab\")|;"); EQ(tab("f()|;"), "f();|"); EQ(tab("v[1|] = 2;"), "v[1]| = 2;");
    EQ(tab("f(a|b)"), "f(a |b)"); EQ(tab("    |}"), "        |}"); EQ(tab("x|"), "x   |"); EQ(tab("|)"), "    |)");
    EQ(tab("a |= 1"), "a   |= 1"); EQ(tab("a|= 1"), "a=| 1");
    EQ(tab("f(a|)\ng(b|)"), "f(a)|\ng(b)|"); EQ(tab("f(a|)\ng|"), "f(a |)\ng   |");
    EQ(tab("$x|$", "latex"), "$x$|"); EQ(tab("\\left(x|\\right)", "latex"), "\\left(x\\right)|"); EQ(tab("\\left\\{x|\\right\\} y", "latex"), "\\left\\{x\\right\\}| y"); EQ(tab("\\[x|\\]", "latex"), "\\[x\\]|"); EQ(tab("a|\\alpha", "latex"), "a   |\\alpha");
    Ed off("f(a|)"); off->opt.tabOut = false; off->tab(); EQ(off.show(), "f(a |)");
}
static void testHtml() {
    // As Matplotlib writes it, and IPython
    auto v = videoIn("<video width=\"400\" height=\"300\" controls autoplay loop>\n  <source type=\"video/mp4\" src=\"data:video/mp4;base64,AAAA\nBBBB\">\n  Your browser does not support the video tag.\n</video>");
    CHECK(v && v->type == "video/mp4" && v->base64 == "AAAA\nBBBB" && v->source.empty() && v->w == 400 && v->h == 300 && v->loop && v->starts);
    v = videoIn("<VIDEO controls  >\n <SOURCE SRC='data:video/webm;codecs=vp9;base64,QUJD' type=video/webm></VIDEO>");
    CHECK(v && v->type == "video/webm" && v->base64 == "QUJD" && v->w == 0 && !v->loop && !v->starts);
    v = videoIn("<b>x</b><video src=\"a&amp;b c.mp4\" width='50%' height=90px />");
    CHECK(v && v->source == "a&b c.mp4" && v->base64.empty() && v->w == 0 && v->h == 90);
    v = videoIn("<video><source src=one.mp4><source src=two.mp4></video>");
    CHECK(v && v->source == "one.mp4");
    CHECK(!videoIn("<video controls></video><source src=\"late.mp4\">"));
    CHECK(!videoIn("<videos src=x>") && !videoIn("no <b>film</b>") && !videoIn("<video src=\"data:video/mp4,abc\">") && !videoIn("<video"));
    for (std::string all = "<video width=\"4\" loop><source type='a' src=\"data:video/mp4;base64,AA\"></video>", part; part.size() < all.size();) { part = all.substr(0, part.size() + 1); videoIn(part); withoutTags(part); }  // cut anywhere

    CHECK(withoutTags("<p>a</p><div>b<br>c</div>") == "a\nb\nc");
    CHECK(withoutTags("<style scoped>td { x }</style><b>t</b><script>if (a < b) c();</script>u") == "tu" && withoutTags("<script>never ends") == "" && withoutTags("1 < 2") == "1 < 2");
    CHECK(isStandIn("<IPython.core.display.HTML object>") && isStandIn("<folium.Map at 0x10>\n") && !isStandIn("   a  b\n0  1  2") && !isStandIn("<xarray.Dataset>\nx: 3") && !isStandIn(""));
    CHECK(needsBrowser("<b>x</b>", "<IPython.core.display.HTML object>") && needsBrowser("<div><SCRIPT>x</SCRIPT></div>", "text") && !needsBrowser("<style></style><table><tr><td>1</table>", "  a\n0 1"));
    CHECK(fileAddress("/a b/\xC3\xBC#?%.html") == "file:///a%20b/%C3%BC%23%3F%25.html" && fileAddress("C:/x/y.html") == "file:///C:/x/y.html");
    std::string page = browserPage("<b>\xC3\xBC</b>", "a<b&c.ipynb", "/my files");
    CHECK(startsWith(page, "\xEF\xBB\xBF<!DOCTYPE html>") && page.find("<title>a&lt;b&amp;c.ipynb</title><base href=\"file:///my%20files/\">") != page.npos && page.find("<b>\xC3\xBC</b>") != page.npos);
    CHECK(browserPage("<HTML><body>x</body></HTML>", "t", "/x") == "\xEF\xBB\xBF<HTML><body>x</body></HTML>" && browserPage("x", "t", "").find("<base") == std::string::npos);
}
static void testGrid() {
    Grid g;
    std::vector<std::string> n = {"a", "b", "c", "d", "e"};
    CHECK(g.split(0, Side::Right) == 1 && g.split(1, Side::Down) == 2 && g.split(0, Side::Up) == 0);
    EQ(g.describe(n), "(a / b) | (c / d)");
    std::vector<Grid::Divider> lines;
    auto r = g.place({10, 0, 1000, 600}, &lines);
    CHECK(r.size() == 4 && lines.size() == 3 && r[3].x == 510 && r[3].y == 300 && r[3].w == 500 && r[3].h == 300);
    for (size_t i = 0; i < lines.size(); i++) if (!lines[i].rows) g.moveDivider((int)i, 260, {10, 0, 1000, 600}, 100, 100);
    r = g.place({10, 0, 1000, 600});
    CHECK(r[0].w == 250 && r[2].x == 260 && r[2].w == 750);
    for (size_t i = 0; i < lines.size(); i++) if (!lines[i].rows) g.moveDivider((int)i, -900, {10, 0, 1000, 600}, 100, 100);
    CHECK(g.place({10, 0, 1000, 600})[0].w == 100);
    Grid back;
    CHECK(back.load(Json::parse(g.save().dump()), 4) && !back.load(g.save(), 3) && !back.load(Json::parse("{\"size\":1,\"kids\":[{}]}"), 1));
    EQ(back.describe(n), g.describe(n));
    g.remove(0); EQ(g.describe(n), "a | (b / c)");
    g.remove(0); EQ(g.describe(n), "a / b");
    g.split(1, Side::Right); g.split(2, Side::Down); EQ(g.describe(n), "a / (b | (c / d))");
    g.remove(1); EQ(g.describe(n), "a / b / c");  // the inner stack joins the outer one
    // Whatever happens, the panes cover the area once.
    std::mt19937 rng(3);  // the same on every system
    auto any = [&](int n) { return (int)(rng() % n); };
    for (int k = 0; k < 20000; k++) {
        int c = g.count();
        if (c < 12 && any(2)) { Side s = (Side)(1 + any(4)); int at = any(c), i = g.splitWithin(at, s, {0, 0, 1200, 900}, 20, 20); CHECK(i < 0 ? g.count() == c : i == at + (s == Side::Right || s == Side::Down) && g.count() == c + 1); }
        else { g.remove(any(c)); CHECK(g.count() == std::max(1, c - 1)); }
        g.moveDivider(any(6), (float)(any(1200)), {0, 0, 1200, 900}, 20, 20);
        double area = 0;
        for (auto& b : g.place({0, 0, 1200, 900})) { area += b.w * b.h; CHECK(b.w >= 19 && b.h >= 19); }
        CHECK(std::fabs(area - 1200 * 900) < 1);
    }
}
static void testFind() {
    Ed e("Foo foo food\nfoo(1, 2)");
    CHECK(e->findAll(Finder("foo", {})).size() == 4);
    CHECK(e->findAll(Finder("foo", {true, false, false})).size() == 3);
    CHECK(e->findAll(Finder("foo", {false, true, false})).size() == 3);
    Finder re("(\\d), (\\d)", {false, false, true});
    CHECK(e->replaceAll(re, "$2-$1", true) == 1);
    EQ(e->doc->line(1), "foo(2-1)");
    CHECK(!Finder("(", {false, false, true}).valid());
    CHECK(e->findAll(Finder("x*", {false, false, true})).empty());
    CHECK(e->findAll(Finder("o+\\b", {false, false, true})).size() == 3);
    e->find(Finder("food", {}), true);
    EQ(e->doc->slice(e->main().range()), "food");
    CHECK(e->find(Finder("Foo", {true}), true) && e->main().lo() == (Pos{0, 0}));
    CHECK(e->find(Finder("foo", {}), false) && e->main().lo() == (Pos{1, 0}));
    Ed u("GRÜN grün");
    CHECK(u->findAll(Finder("grün", {})).size() >= 1);
}
// One letter for every byte: s string, b bracket, . plain text and so on
static std::string kinds(const std::string& text) {
    std::string out;
    int state = 0;
    bool first = true;
    for (auto& l : split(text, '\n')) {
        std::vector<Token> t;
        state = lexLine(*langById("python"), l, state, &t);
        std::string k(l.size(), ' ');
        for (auto& x : t) for (int i = x.start; i < x.start + x.len; i++) { if (i < (int)k.size() && k[i] == ' ') k[i] = ".ktfsncCpobKB"[(int)x.kind]; else CHECK(false); }
        out += (first ? "" : "/") + k;
        first = false;
    }
    return out + (state ? "+" : "");
}
static void testFStrings() {
    EQ(kinds("f'a{b}c'"), "sssb.bss");
    EQ(kinds("x = '{b}'"), ". o sssss");
    EQ(kinds("f'{{a}} {b!r:>{w}.2f}' + c"), "ssssssssb.oo.sb.bsssbs o .");
    EQ(kinds("f'{x=}' f'{a[1:2]}'"), "ssb.obs ssb.bn.nbbs");
    EQ(kinds("f'{a != b}'"), "ssb. oo .bs");
    EQ(kinds("f'{d[\"k\"]}' + 1"), "ssb.bsssbbs o n");
    EQ(kinds("f'{d['k']}' + 1"), "ssb.bsssbbs o n");  // since Python 3.12
    EQ(kinds("f'{f\"{a}\"}' + 1"), "ssbssb.bsbs o n");
    EQ(kinds("f'{a' + 1"), "ssb.s o n");  // not finished yet
    EQ(kinds("f'{a\nb"), "ssb./.");
    EQ(kinds("rf'\\{a}' + 1"), "ssssb.bs o n");
    EQ(kinds("f'\\N{DASH}\\'{a}'"), "ssssssssssssb.bs");
    EQ(kinds("t'{a}'"), "ssb.bs");
    EQ(kinds("f'{ {1: 2}[1] }' + 1"), "ssb bn. nbbnb bs o n");
    EQ(kinds("f\"\"\"a {b +\n c} \"d\" {e:\n>3}\"\"\" + 1"), "ssssssb. o/ .bsssssb../ssbsss o n");
    EQ(kinds("f'''{a\n\n''' + 1"), "ssssb.//sss o n");
    EQ(kinds("f'''{a\n}''"), "ssssb./bss+");
    std::string deep;
    for (int i = 0; i < 3000; i++) deep += "f'{f\"{";
    CHECK(kinds(deep).size() == deep.size());
    // Typing: braces come in pairs where they start code, and code in them is no text
    { Ed e("x = f'|'", "python"); for (auto* t : {"{", "a", "["}) e->type(t); EQ(e.show(), "x = f'{a[|]}'"); for (auto* t : {"\"", "k", "\"", "]", "}"}) e->type(t); EQ(e.show(), "x = f'{a[\"k\"]}|'"); }
    { Ed e("x = '|'", "python"); e->type("{"); EQ(e.show(), "x = '{|'"); }
    { Ed e("x = f'a|b'", "python"); e->type("{"); EQ(e.show(), "x = f'a{|b'"); }
    { Ed e("x = f'''\n|\n'''", "python"); e->type("{"); EQ(e.show(), "x = f'''\n{|}\n'''"); }
    { Ed e("x = f'|'", "python"); for (char ch : std::string("{{no}} {a}{{")) e->type(std::string(1, ch)); EQ(e.show(), "x = f'{{no}} {a}{{|'"); }
    { Ed e("x = {|}", "python"); e->type("{"); EQ(e.show(), "x = {{|}}"); }
    { Ed e("x = f'|'", "python"); e->type("("); EQ(e.show(), "x = f'(|'"); }
}
static std::string lexed(Document& d) {
    std::string out;
    for (int l = 0; l < d.lineCount(); l++) { for (auto& t : d.tokens(l)) out += std::to_string(t.start) + ":" + std::to_string(t.len) + ":" + std::to_string((int)t.kind) + " "; out += "/"; }
    return out;
}
static void testWrap() {
    auto starts = [](const std::string& s, int columns, int tab = 4) { std::vector<int> r; for (auto& x : Wrap::split(s, columns, tab)) r.push_back(x.start); return r; };
    using V = std::vector<int>;
    CHECK(starts("", 10) == V({0}));
    CHECK(starts("0123456789", 10) == V({0}));
    CHECK(starts("01234567890", 10) == V({0, 10}));
    CHECK(starts("one two three four", 10) == V({0, 8}));       // "three four" just fits
    CHECK(starts("aaaa bbbbb cccc", 10) == V({0, 11}));          // one blank hangs over the edge
    CHECK(starts("aaaa bbbbb  cc", 10) == V({0, 11}));
    CHECK(starts("call(first, second)", 12) == V({0, 12}));
    CHECK(starts("alpha->beta", 7) == V({0, 7}));                // not between - and >
    CHECK(starts("value 3.14159", 9) == V({0, 6}));              // nor inside a number
    CHECK(starts("\u6f22\u5b57\u6f22\u5b57\u6f22\u5b57", 5) == V({0, 6, 12}));
    CHECK(starts("\tab\tcdefgh", 10) == V({0, 4}));
    auto r = Wrap::split("    one two three four", 12, 4);
    CHECK(r.size() == 3 && r[1].shift == 4 && r[1].start == 12 && r[1].cell == 12);
    CHECK(Wrap::split(std::string(30, ' ') + "x y z", 32, 4)[1].shift == 0);  // too far in to keep

    Editor e(Document::fromText("a.txt", "short\n    one two three four five six\nend"));
    e.opt.tabSize = 4;
    CHECK(e.wrap.set(*e.doc, 12, 4) && !e.wrap.set(*e.doc, 12, 4));
    CHECK(e.wrap.top(3) == 6 && e.wrap.at(3, 3) == std::pair(1, 2) && e.wrap.at(99, 3) == std::pair(2, 0) && e.wrap.at(-1, 3) == std::pair(0, 0));
    e.setCursor({0, 5});
    e.move(Editor::Line, 1, false);
    CHECK(e.main().head == Pos(1, 5));
    e.move(Editor::Line, 1, false);
    CHECK(e.main().head == Pos(1, 13));
    e.move(Editor::LineEdge, 1, true);
    CHECK(e.main().head == Pos(1, 17));
    e.move(Editor::LineEdge, 1, false);
    CHECK(e.main().head == Pos(1, 31));
    e.move(Editor::Line, -1, false);                             // keeps to the ends, as at the end of a line
    CHECK(e.main().head == Pos(1, 22));
    e.move(Editor::LineEdge, -1, false);
    CHECK(e.main().head == Pos(1, 18));
    e.move(Editor::LineEdge, -1, false);
    CHECK(e.main().head == Pos(1, 4));
    e.addCursorVertical(1);
    CHECK(e.cursors.size() == 2 && e.cursors[1].head == Pos(1, 12));
    e.columnSelect({1, 4}, 4, {1, 25}, 7);
    CHECK(e.cursors.size() == 4 && e.cursors[2].lo() == Pos(1, 18) && e.cursors[2].hi() == Pos(1, 21));

    // Edits keep the rows as if they had been counted anew
    std::mt19937 rnd(11);
    const char* bits[] = {"word ", "x", "\n", "\t", "\u6f22", "(a, b)", "\n\n    ", "long-ish.name ", "e\u0301", "\U0001F44D\U0001F3FD"};
    for (int round = 0; round < 30; round++) {
        std::string text;
        for (int i = 0; i < 200; i++) text += bits[rnd() % 10];
        Editor a(Document::fromText("a.txt", text));
        int width = 10 + rnd() % 40;
        a.wrap.set(*a.doc, width, 4);
        for (int step = 0; step < 40; step++) {
            auto any = [&] { int l = rnd() % a.doc->lineCount(); auto& s = a.doc->line(l); size_t c = s.empty() ? 0 : rnd() % (s.size() + 1); while (c > 0 && c < s.size() && ((unsigned char)s[c] & 0xC0) == 0x80) c--; return Pos{l, (int)c}; };
            Pos x = any(), y = any();
            if (y < x) std::swap(x, y);
            if (y.line > x.line + 3) y = x;
            std::string t;
            for (int i = rnd() % 5; i-- > 0;) t += bits[rnd() % 10];
            if (rnd() % 6) a.applyEdits({{{x, y}, t}}); else a.undo();
            Wrap fresh;
            fresh.set(*a.doc, width, 4);
            int n = a.doc->lineCount();
            bool same = fresh.top(n) == a.wrap.top(n), whole = true;
            for (int l = 0; l < n; l++) {
                same &= fresh.top(l) == a.wrap.top(l);
                auto& rows = a.wrap.rows(*a.doc, l);
                for (int k = 0; k < (int)rows.size(); k++) {
                    int end = a.wrap.end(*a.doc, l, k);
                    whole &= a.wrap.cell(*a.doc, {l, end}, k, 4) <= width + 4 && (end > rows[k].start || rows.size() == 1);
                    // Every place in a row is found again from where it is drawn
                    for (int c = rows[k].start; c < end; c = (int)nextGrapheme(a.doc->line(l), c)) whole &= a.wrap.rowOf(*a.doc, {l, c}) == k && a.wrap.pos(*a.doc, l, k, a.wrap.cell(*a.doc, {l, c}, k, 4), 4) == Pos(l, c);
                }
            }
            CHECK(same); CHECK(whole);
        }
    }
}
static void testRandomEdits() {
    // Random edits must agree with a plain string model, undo must restore everything,
    // incremental highlighting must equal highlighting from scratch, and server sync must converge.
    std::mt19937 rng(7);
    const char* bits[] = {"/*", "*/", "\"", "\n", "a", "b(", ")", "\n\n", "R\"x(", ")x\"", "é", "// ", "#if ", "\\", "😀", "'''", "\"\"\"", "#|", "|#", ";"};
    for (const char* lang : {"cpp", "python", "commonlisp", "latex", "bibtex"})
        for (int round = 0; round < 60; round++) {
            auto d = std::make_shared<Document>();
            d->setText(std::string(lang) == "python" ? "x = f'''a {b[\"c\"]:>{w}}\n{d} e\n'''\ny = f'{z}'\n" : "int main() {\n  /* x */ return 0;\n}\n");
            d->lang = langById(lang);
            std::string start = d->text();
            Document mirror;
            mirror.setText(start);
            d->listeners.push_back([&](const Change& c) {
                Pos a{c.start.line, (int)byteFromUtf16(mirror.line(c.start.line), c.startU16)}, b{c.oldEnd.line, (int)byteFromUtf16(mirror.line(c.oldEnd.line), c.oldEndU16)};
                mirror.apply({{{a, b}, c.text}});
            });
            for (int k = 0; k < 40; k++) {
                auto rnd = [&] { int l = rng() % d->lineCount(); auto& s = d->line(l); size_t c = s.empty() ? 0 : rng() % (s.size() + 1); while (c && c < s.size() && ((unsigned char)s[c] & 0xC0) == 0x80) c--; return Pos{l, (int)c}; };
                Pos a = rnd(), b = rng() % 3 ? a : rnd();
                if (b < a) std::swap(a, b);
                if (rng() % 2) d->tokens(rng() % d->lineCount());
                d->apply({{{a, b}, bits[rng() % 20]}});
            }
            Document fresh;
            fresh.setText(d->text());
            fresh.lang = d->lang;
            bool same = lexed(*d) == lexed(fresh);
            CHECK(same);
            CHECK(mirror.text() == d->text());
            std::string final = d->text();
            std::vector<Cursor> cs;
            while (d->undo(cs)) {}
            CHECK(d->text() == start);
            while (d->redo(cs)) {}
            CHECK(d->text() == final);
        }
}
static void testNotebook(const std::string& dir) {
    // As Jupyter writes them: one space per level, sorted names. The numbers, escapes and unknown parts must survive.
    const std::string file = R"nb({
 "cells": [
  {
   "cell_type": "markdown",
   "id": "aa-1",
   "metadata": {},
   "source": [
    "# Title\n",
    "Some \"text\" with ä and \u001b"
   ]
  },
  {
   "cell_type": "code",
   "execution_count": 3,
   "id": "bb",
   "metadata": {
    "x": 1.10,
    "y": 12345678901234567890,
    "z": NaN
   },
   "outputs": [
    {
     "name": "stdout",
     "output_type": "stream",
     "text": [
      "1\n"
     ]
    }
   ],
   "source": [
    "import os\n",
    "\n",
    "def f(x):\n",
    "    return '''a"
   ]
  },
  {
   "cell_type": "code",
   "execution_count": null,
   "id": "cc",
   "metadata": {},
   "outputs": [],
   "source": "print(1)\n%time f(2)"
  },
  {
   "cell_type": "raw",
   "id": "dd",
   "metadata": {},
   "source": []
  }
 ],
 "metadata": {
  "kernelspec": {
   "display_name": "Python 3",
   "language": "python",
   "name": "python3"
  }
 },
 "nbformat": 4,
 "nbformat_minor": 5
}
)nb";
    std::string err, path = dir + "/a.ipynb", back;
    CHECK(sys::saveFile(path, file, err));
    auto d = Document::open(path, err);
    CHECK(d && d->notebook);
    CHECK(d->cells().size() == 4 && d->cells()[1].type == 'c' && d->cells()[1].key == "bb" && d->cells()[3].type == 'r');
    EQ(d->notebook->dump(*d), file);
    Editor e(d);
    CHECK((e.main().head == Pos{1, 0}));  // never on a border
    // Each cell is read on its own: the open text in one does not colour the next.
    int print = d->cells()[2].first;
    CHECK(!d->tokens(print).empty() && d->tokens(print)[0].kind != Tok::String);
    CHECK(d->bracketDepth(print) == 0);
    // Code for language servers has the same lines, without the rest
    auto code = split(notebookCode(*d), '\n');
    CHECK((int)code.size() == d->lineCount());
    EQ(code[1], ""); EQ(code[print], "print(1)"); EQ(code[print + 1], "pass");
    auto texts = [&] { std::string s; for (auto& c : d->cells()) s += (s.empty() ? "" : "|") + std::string(1, c.type) + cellSource(*d, c); return s; };
    const std::string start = texts();
    // Keys at the edges
    e.backspace(Editor::Char);
    EQ(texts(), start);
    e.setCursor({print, 0}); e.backspace(Editor::Char); e.backspace(Editor::Word); e.backspace(Editor::LineEdge);
    EQ(texts(), start);
    e.setCursor({print + 1, 10}); e.del(Editor::Char); e.del(Editor::Word); e.joinLines();
    EQ(texts(), start);
    e.moveLines(1); EQ(texts(), start);
    e.move(Editor::Char, 1, false); CHECK((e.main().head == Pos{d->cells()[3].first, 0}));
    e.move(Editor::Char, -1, false); CHECK((e.main().head == Pos{print + 1, 10}));
    e.setCursor({print, 3}); e.move(Editor::Line, -1, false); CHECK((e.main().head == Pos{d->cells()[1].last, 3}));
    e.move(Editor::Line, 1, false); CHECK((e.main().head == Pos{print, 3}));
    e.move(Editor::Line, -1, true); CHECK(e.main().head.line == print);
    e.move(Editor::Doc, -1, false); CHECK((e.main().head == Pos{d->cells()[2].first, 0}));  // stays in the cell
    e.setCursor({1, 0});
    e.move(Editor::Line, -1, false); CHECK((e.main().head == Pos{1, 0}));
    e.setCursor({print, 0}); e.selectAll(); e.type("x"); EQ(cellSource(*d, d->cells()[2]), "x"); e.undo(); EQ(texts(), start);
    e.setCursor({print + 1, 0}); e.deleteLines(); EQ(cellSource(*d, d->cells()[2]), "print(1)");
    e.deleteLines(); EQ(cellSource(*d, d->cells()[2]), ""); e.undo(); e.undo(); EQ(texts(), start);
    e.setCursor({print + 1, 0}); e.moveLines(-1); EQ(cellSource(*d, d->cells()[2]), "%time f(2)\nprint(1)"); e.undo(); EQ(texts(), start);
    e.setCursor({print + 1, 0}); e.copyLines(1); EQ(cellSource(*d, d->cells()[2]), "print(1)\n%time f(2)\n%time f(2)"); e.undo();
    // An import added at the top by a language server goes below the first border
    e.applyEdits({{{{0, 0}, {0, 0}}, "import re\n"}}); CHECK(startsWith(texts(), "mimport re\n# Title")); e.undo(); EQ(texts(), start);
    CHECK(!d->dirty());
    // Whole cells
    insertCell(e, 1, 'c', "new"); CHECK(d->cells().size() == 5 && e.main().head.line == d->cells()[1].first);
    moveCell(e, 1, 1); EQ(cellSource(*d, d->cells()[2]), "new"); CHECK(e.main().head.line == d->cells()[2].first);
    moveCell(e, 2, 1); moveCell(e, 3, 1); moveCell(e, 4, 1); EQ(cellSource(*d, d->cells()[4]), "new");
    deleteCell(e, 4); EQ(texts(), start);
    deleteCell(e, 1); CHECK(d->cells().size() == 3); e.undo(); EQ(texts(), start);
    CHECK(d->notebook->records["bb"].json["outputs"].a.size() == 1);
    e.setCursor({print, 5}); splitCell(e); EQ(cellSource(*d, d->cells()[2]), "print"); EQ(cellSource(*d, d->cells()[3]), "(1)\n%time f(2)");
    joinCells(e, 2); EQ(cellSource(*d, d->cells()[2]), "print\n(1)\n%time f(2)"); e.undo(); e.undo(); EQ(texts(), start);
    e.setCursor({print + 1, 0}); splitCell(e); EQ(cellSource(*d, d->cells()[2]), "print(1)"); EQ(cellSource(*d, d->cells()[3]), "%time f(2)"); e.undo();
    e.setCursor({print, 8}); splitCell(e); EQ(cellSource(*d, d->cells()[2]), "print(1)"); EQ(cellSource(*d, d->cells()[3]), "%time f(2)"); e.undo(); EQ(texts(), start);
    changeCell(e, 1, 'm'); CHECK(d->notebook->dump(*d).find("execution_count\": 3") == std::string::npos);
    e.undo(); EQ(d->notebook->dump(*d), file);
    headCell(e, 1, 2); CHECK(d->cells()[1].type == 'm' && startsWith(cellSource(*d, d->cells()[1]), "## ")); headCell(e, 1, 3); CHECK(startsWith(cellSource(*d, d->cells()[1]), "### ") && cellSource(*d, d->cells()[1])[4] != '#');
    e.undo(); e.undo(); EQ(d->notebook->dump(*d), file);
    e.setCursor({print + 1, 0}); while (d->cells().size() > 1) deleteCell(e, 0);
    deleteCell(e, 0); EQ(texts(), "c");
    while (d->dirty()) e.undo();
    EQ(d->notebook->dump(*d), file);
    // Changes made elsewhere come in as one step
    std::string other = file; other.replace(other.find("import os"), 9, "import re");
    CHECK(sys::saveFile(path, other, err) && d->reload(err)); EQ(d->notebook->dump(*d), other);
    e.undo(); CHECK(texts() == start && d->dirty()); e.redo();
    // Comparing with a commit works on the cells
    { auto m = diffMarks(notebookLines(file), split(d->text(), '\n')); CHECK(std::count_if(m.begin(), m.end(), [](char c) { return c != 0; }) == 1); }
    // Other shapes
    for (std::string bad : {"{", "[]", "{\"cells\": 3}", "{\"worksheets\": [], \"nbformat\": 3}", "{\"cells\": [1], \"nbformat\": 4}"}) { auto x = Document::fromText("/x.ipynb", bad); CHECK(!x->notebook && !x->notice.empty() && x->text() == bad); }
    { auto x = Document::fromText("/x.ipynb", ""); CHECK(x->notebook && x->cells().size() == 1); auto y = Document::fromText("/x.ipynb", x->notebook->dump(*x)); CHECK(y->notebook && y->cells().size() == 1); }
    { std::string flat = "{\"cells\":[{\"cell_type\":\"code\",\"metadata\":{},\"outputs\":[],\"source\":\"a\\nb\",\"execution_count\":null}],\"metadata\":{},\"nbformat\":4,\"nbformat_minor\":2}"; auto x = Document::fromText("/x.ipynb", flat); EQ(x->notebook->dump(*x), flat); }
    // Whatever is typed, pasted or deleted, the borders stay as they are.
    std::mt19937 rng(5);
    const char* bits[] = {"a", "\n", "x\ny", "", "", "'''", "(", "b\n", "\n\n", "    "};
    for (int round = 0; round < 60; round++) {
        auto x = Document::fromText("/x.ipynb", file);
        Editor w(x);
        std::string before = x->text();
        for (int k = 0; k < 60; k++) {
            auto rnd = [&] { int l = rng() % x->lineCount(); return Pos{l, (int)(rng() % (x->line(l).size() + 1))}; };
            std::vector<Edit> es;
            for (int i = 0; i < 1 + (int)(rng() % 3); i++) { Pos a = rnd(), b = rnd(); if (b < a) std::swap(a, b); if (rng() % 2) b = a; es.push_back({{a, b}, bits[rng() % 10]}); }
            int op = rng() % 9;
            switch (op) {
                case 0: w.applyEdits(es); break;
                case 1: w.select(es[0].range); w.type(bits[rng() % 10]); break;
                case 2: w.setCursor(es[0].range.start); w.deleteLines(); break;
                case 3: w.setCursor(es[0].range.start); w.addCursor(Cursor::at(es[0].range.end)); w.backspace(Editor::Word); break;
                case 4: w.setCursor(es[0].range.start); w.moveLines(rng() % 2 ? 1 : -1); break;
                case 5: w.setCursor(es[0].range.start); w.addCursor(Cursor::at(es[0].range.end)); w.copyLines(1); break;
                case 6: w.setCursor(es[0].range.start); w.joinLines(); w.del(Editor::Word); break;
                case 7: w.setCursor(es[0].range.start); w.newline(); w.toggleComment(); break;
                case 8: w.select(es[0].range); w.cut(); w.paste("p\n", true); break;
            }
            auto& c = x->cells();
            bool ok = c.size() == 4 && c[0].head == 0 && c[0].key == "aa-1" && c[1].key == "bb" && c[2].key == "cc" && c[3].key == "dd";
            for (auto& i : c) ok &= i.last >= i.first;
            for (auto& i : w.cursors) ok &= !Notebook::marker(x->line(i.head.line)) && !Notebook::marker(x->line(i.anchor.line));
            CHECK(ok);
            if (!ok) { std::string t = x->text(); std::replace(t.begin(), t.end(), Notebook::kMark, '@'); printf("borders broken in round %d, step %d, change %d, caret in line %d:\n%s\n", round, k, op, w.main().head.line, t.c_str()); break; }
        }
        while (x->dirty()) { auto r = x->revision; w.undo(); if (r == x->revision) break; }
        CHECK(x->text() == before);
    }
}
static void testDiff() {
    auto run = [](std::vector<std::string> base, const std::string& now) { auto m = diffMarks(base, split(now, '\n')); std::string s; for (char c : m) s += "-AMD"[(int)c]; return s; };
    EQ(run({"a", "b", "c"}, "a\nb\nc"), "---");
    EQ(run({"a", "c"}, "a\nb\nc"), "-A-");
    EQ(run({"a", "b", "c"}, "a\nx\nc"), "-M-");
    EQ(run({"a", "b", "c"}, "a\nc"), "-D");
    EQ(run({"a", "b", "c", "d", "e"}, "x\na\nb\nd\ny\ne"), "A--DA-");
    std::mt19937 rng(3);
    for (int i = 0; i < 300; i++) {  // unmarked lines must be a common subsequence
        std::vector<std::string> a; std::string b; int m = 1 + rng() % 12;
        for (int k = rng() % 12 + 1; k > 0; k--) a.push_back(std::string(1, 'a' + rng() % 4));
        for (int k = 0; k < m; k++) b += (k ? "\n" : "") + std::string(1, 'a' + rng() % 4);
        std::string s = run(a, b); size_t at = 0; bool ok = true;
        for (int k = 0; k < m; k++) if (s[k] == '-' || s[k] == 'D') { while (at < a.size() && a[at][0] != b[k * 2]) at++; if (at++ >= a.size()) ok = false; }
        CHECK(ok);
    }
}
static void makeDir(const std::string& p) { std::string e; sys::makeFolder(p, e); }
static void testFiles(const std::string& dir) {
    std::string err, p = dir + "/crlf.txt";
    writeTextFile(p, "a\r\nb\r\n");
    namespace fs = std::filesystem;
    std::error_code no;
    if (!sys::kWindows) fs::permissions(sys::native(p), fs::perms(0755));
    fs::create_symlink(sys::native(p), sys::native(dir + "/link.txt"), no);
    CHECK(!no);
    auto d = Document::open(dir + "/link.txt", err);
    CHECK(d && d->crlf && d->lineCount() == 3);
    d->apply({{{{0, 1}, {0, 1}}, "ü\nz"}});
    CHECK(d->dirty() && d->save(err) && !d->dirty() && !d->changedOnDisk());
    EQ(readTextFile(p), "aü\r\nz\r\nb\r\n");
    CHECK(fs::is_symlink(sys::native(dir + "/link.txt")));
    CHECK(sys::kWindows || (fs::status(sys::native(p)).permissions() & fs::perms(0777)) == fs::perms(0755));
    {
        // Moving, copying and the names Windows has trouble with
        std::string e, deep = dir;
        for (int i = 0; i < 12; i++) { deep += "/a rather long folder name \xC3\xBC"; makeDir(deep); }
        CHECK(sys::saveFile(deep + "/x.txt", "deep", e)); EQ(readTextFile(deep + "/x.txt"), "deep");
        CHECK(sys::duplicate(deep + "/x.txt", deep + "/y.txt", e) && !sys::duplicate(deep + "/x.txt", deep + "/y.txt", e) && !e.empty());
        CHECK(sys::duplicate(dir + "/a rather long folder name \xC3\xBC", dir + "/copy", e) && sys::entries(dir + "/copy").size() == 1);
        CHECK(sys::move(deep + "/y.txt", dir + "/z.txt", e) && !fileExists(deep + "/y.txt")); EQ(readTextFile(dir + "/z.txt"), "deep");
        CHECK(!sys::readFile(dir + "/nothing", deep, e) && !e.empty());
    }
    writeTextFile(p, "new\r\nb\r\nlast");
    CHECK(d->changedOnDisk() && d->reload(err) && !d->dirty());
    EQ(d->text(), "new\nb\nlast");
    for (std::string t : {"", "x", "new\r\nb", "\r\n\r\nq", "new\r\nb\r\nlast\r\n"}) { writeTextFile(p, t); d->crlf = true; CHECK(d->reload(err)); std::string w = t; std::erase(w, '\r'); EQ(d->text(), w); }
    writeTextFile(dir + "/bin", std::string("a\0b", 3));
    CHECK(!Document::open(dir + "/bin", err));
    CHECK(!Document::open(dir, err));
}
static void testConfig(const std::string& dir) {
    Config c(dir + "/cfg/nib");
    c.createDefaults();
    // The settings that the git plugin brings are in the file as well.
    Json git = Json::parse(readTextFile(RES "/plugins/git/plugin.json"));
    for (auto& [k, v] : git["settings"].o) c.pluginDefaults[k] = v;
    c.load("");
    for (auto& p : c.problems) printf("problem: %s\n", p.c_str());
    CHECK(c.problems.empty());
    // Built-in themes must stay readable: WCAG contrast of every text colour against what it sits on.
    auto lum = [](Color x) { auto f = [](float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }; return 0.2126f * f(x.r) + 0.7152f * f(x.g) + 0.0722f * f(x.b); };
    auto contrast = [&](Color a, Color b) { float x = lum(a), y = lum(b); return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f); };
    std::set<std::string> names;
    for (auto& t : builtinThemes()) {
        CHECK(names.insert(t.name).second);
        auto readable = [&](const char* what, Color a, Color b, float least) {
            if (contrast(a, b) < least) printf("%s: %s has contrast %.2f\n", t.name.c_str(), what, contrast(a, b));
            CHECK(contrast(a, b) >= least);
        };
        for (size_t i = 0; i < (size_t)Tok::Count; i++) readable("syntax", t.syntax[i], t.background, i == (size_t)Tok::Comment ? 3.8f : 4.5f);
        for (Color b : {t.background, t.panel}) readable("text", t.text, b, 7);
        readable("selected text", t.text, t.selection, 4.5f);
        for (Color b : {t.background, t.panel}) { readable("muted", t.muted, b, 4.5f); readable("error", t.error, b, 4.5f); readable("warning", t.warning, b, 4); }
        readable("accent", t.accent, t.panel, 4.5f);
    }
    {
        Document d;
        d.path = "a.cpp";
        d.setText("int f() {\n  g((1), '(');\n  // ((\n}\n)\nint x;\n");
        d.detectLang();
        CHECK(d.tokens(0)[0].kind == Tok::Builtin);
        CHECK(d.bracketDepth(1) == 1 && d.bracketDepth(3) == 1 && d.bracketDepth(4) == 0 && d.bracketDepth(5) == 0);
        d.apply({{{{1, 0}, {1, 0}}, "{ "}});
        CHECK(d.bracketDepth(3) == 2 && d.bracketDepth(4) == 1);
    }
    {
        // The Windows shortcuts: known commands, no Mac keys, and nothing bound twice for the same situation.
        std::set<std::string> known = {"workbench.action.files.openFolder", "workbench.action.showMenu"}, seen;
        for (auto& b : defaultBindings(false)) known.insert(b.command);
        for (auto& b : defaultBindings(true)) {
            std::string k = b.chords[0] + (b.chords.size() > 1 ? " " + b.chords[1] : "");
            if (!known.count(b.command)) printf("unknown command %s\n", b.command.c_str());
            CHECK(known.count(b.command) && k.find("cmd") == std::string::npos);
            if (!seen.insert(k + "|" + b.when).second) { printf("bound twice: %s\n", k.c_str()); CHECK(false); }
            CHECK(b.chords.size() > 1 || k != "ctrl+k");
        }
    }
    EQ(dirName("C:/a/b"), "C:/a"); EQ(dirName("C:/a"), "C:/"); EQ(dirName("C:/"), "C:/"); EQ(dirName("/a"), "/"); EQ(dirName("a"), ".");
    EQ(uriToPath("file:///c%3A/a%20b/x.c"), "C:/a b/x.c"); EQ(pathToUri("C:/a b/x.c"), "file:///C:/a%20b/x.c"); EQ(uriToPath("file:///a/b"), "/a/b");
    std::string err;
    CHECK(c.setValue("editor.fontFamily", "Geist Mono", err) && c.setValue("editor.rulers", Json::array({80, 100}), err) && c.setValue("editor.cursorStyle", "block", err) && c.setValue("languages", Json::object(), err));
    CHECK(c.filesChanged());
    c.load("");
    CHECK(c.problems.empty());
    EQ(c.settings.fontFamily, "Geist Mono");
    CHECK(c.settings.rulers.size() == 2 && c.settings.cursorStyle == "block");
    CHECK(readTextFile(c.settingsPath()).find("// Bundled fonts") != std::string::npos);
    writeTextFile(c.settingsPath(), "{ \"editor.fontSize\": 15, \"nope\": 1, \"editor.tabSize\": \"x\", \"theme.overrides\": {\"Spruce\": {\"accent\": \"#ff0000\"}} }");
    c.load("");
    CHECK(c.problems.size() == 2 && c.settings.fontSize == 15 && c.dark.accent.r == 1 && c.dark.accent.g == 0);
    writeTextFile(c.settingsPath(), "{ \"editor.fontSize\": 18,,, ");
    c.load("");
    CHECK(c.problems.size() == 1 && c.settings.fontSize == 15);
    writeTextFile(c.settingsPath(), "{}");
    CHECK(c.setValue("editor.fontSize", 20, err)); c.load(""); CHECK(c.settings.fontSize == 20);
    {
        std::string p = dir + "/py";
        for (auto* x : {"", "/.git", "/.venv", "/.venv/lib", "/.venv/lib/python3.11", "/sub", "/other"}) makeDir((p + x));
        EQ(pythonEnv(p).version, "");
        writeTextFile(p + "/pyproject.toml", "[project]\nrequires-python = \">=3.10,<4\"\n");
        EQ(pythonEnv(p).version, "3.10");
        writeTextFile(p + "/.python-version", "cpython-3.12.4\n");
        EQ(pythonEnv(p).version, "3.12");
        writeTextFile(p + "/.venv/pyvenv.cfg", "home = /evil/bin\nversion = 3.11.9\n");
        auto e = pythonEnv(p + "/sub");
        EQ(e.version, "3.11");
        CHECK(e.packages.size() == 1 && !startsWith(e.interpreter, p) && e.interpreter.find("evil") == std::string::npos);
        writeTextFile(p + "/other/pyproject.toml", "[project]\nrequires-python = \"~=3.9\"\n");
        EQ(pythonRoot(p + "/other/a.py", p), p + "/other");
        EQ(pythonRoot(p + "/sub/a.py", p), p);
        EQ(pythonVersionIn(">= 13.3, 3.13"), "3.13");
    }
    {
        // Commands for the palette: what fits best wins, and "" takes a line away.
        writeTextFile(c.settingsPath(), R"({"commands": {"run": {"cpp": "make", "*.test.py": "pytest ${file}", "src/*.py": "s", "go": ""}, "/build": "make all", "bad name": "x", "lint": {"klingon": "x", "python": 3}, "gone": {}}})");
        c.load("");
        CHECK(c.problems.size() == 3 && c.settings.commands.size() == 4);
        auto line = [&](const char* name, const char* rel, const char* lang) { auto* l = slashLine(c.settings.commands[name], std::string("/p/") + rel, rel, lang); return l ? l->line : std::string("-"); };
        EQ(line("run", "a.py", "python"), "${python} ${file}"); EQ(line("run", "src/a.test.py", "python"), "pytest ${file}"); EQ(line("run", "src/a.py", "python"), "s");
        EQ(line("run", "a.cpp", "cpp"), "make"); EQ(line("run", "a.go", "go"), "-"); EQ(line("run", "a.ipynb", ""), ">notebook.execute");
        EQ(line("build", "a.go", "go"), "make all"); EQ(line("lint", "a.py", "python"), "ruff check ${file}"); EQ(line("format", "a.py", "python"), "ruff format ${file}"); EQ(line("format", "a.cpp", "cpp"), "-");
        // Flags to suggest: a list or with notes, and the built-in ones stay as long as the line does
        auto flags = [&](const char* name, const char* lang) { std::string r; auto* l = slashLine(c.settings.commands[name], "/p/a", "a", lang); if (l) for (auto& [f, note] : l->flags) r += f + (note.empty() ? "" : ":" + note) + " "; return r; };
        CHECK(flags("lint", "python").find("--fix:") == 0);
        writeTextFile(c.settingsPath(), R"({"commands": {"lint": {"python": "ruff check ${file}", "cpp": {"run": "tidy", "flags": ["--fix", "-p="]}, "latex": {"flags": {"-q": "quiet", "-v": ""}}}, "run": {"python": {"run": "py ${file}"}}, "all": {"*": {"run": "make", "flags": ["-j"]}}}})");
        c.load("");
        CHECK(c.problems.empty() && flags("lint", "python").find("--fix:") == 0);
        EQ(flags("lint", "cpp"), "--fix -p= "); EQ(line("lint", "a.cpp", "cpp"), "tidy"); EQ(flags("lint", "latex"), "-q:quiet -v "); EQ(line("lint", "a.tex", "latex"), "chktex ${file}"); EQ(line("run", "a.py", "python"), "py ${file}"); EQ(flags("all", "go"), "-j ");
        writeTextFile(c.settingsPath(), R"({"commands": {"lint": {"python": "flake8 ${file}", "go": {"flags": ["-x"]}, "cpp": {"run": "t", "flags": ["a b", 3, "-y"], "nope": 1}, "c": {"run": "t", "flags": "-x"}}}})");
        c.load("");
        CHECK(c.problems.size() == 5); EQ(flags("lint", "python"), ""); EQ(line("lint", "a.go", "go"), "-"); EQ(flags("lint", "cpp"), "-y "); EQ(line("lint", "a.c", "c"), "t");
        auto x = [](const std::string& l, const std::string& file, ShellKind k, const std::string& args = "") { return expandLine(l, {{"file", file}, {"python", file}}, args, k); };
        auto P = ShellKind::Posix, W = ShellKind::PowerShell;
        EQ(x("run ${file}", "/a/b.py", P), "run /a/b.py"); EQ(x("run ${file}", "/a b/$(x).py", P, "-v"), "run '/a b/$(x).py' -v"); EQ(x("run ${args} ${file}", "/a", P, "-v"), "run -v /a");
        EQ(x("run ${file}", "/it's", P), "run '/it'\\''s'"); EQ(x("run \"${file}\"", "/a b", P), "run \"\"'/a b'\"\""); EQ(x("run ${HOME} $x", "/a", P), "run ${HOME} $x");
        EQ(x("run ${file}", "-rf", P), "run '-rf'"); EQ(x("run ${file}", "/a\nb", P), ""); EQ(x("run ${file}", "/a\\", ShellKind::Fish), "run '/a\\\\'");
        EQ(x("${python} ${file}", "C:/a b/x", W), "& 'C:/a b/x' 'C:/a b/x'"); EQ(x("a; ${file}", "C:/a b", W), "a; & 'C:/a b'"); EQ(x("run \"${file}\"", "C:/$a b", W), "run \"C:/`$a b\"");
        EQ(x("run ${file}", "C:/a\xE2\x80\x99; b", W), "run 'C:/a\xE2\x80\x99\xE2\x80\x99; b'"); EQ(x("run ${file}", "C:/a b", ShellKind::Cmd), "run \"C:\\a b\"");
        CHECK(shellKind("powershell") == W && shellKind("C:/x/CMD.EXE") == ShellKind::Cmd && shellKind("/bin/zsh") == P && shellKind("fish") == ShellKind::Fish);
#ifndef _WIN32
        // What a real shell makes of it
        for (std::string name : {"/a b", "/it's", "/$(echo no)`echo no`", "/\\!\"#*;&|", "/\xC3\xA4 \xE2\x80\x99"})
            for (std::string l : {"printf %s ${file}", "printf %s \"${file}\"", "printf %s '${file}'"}) {
                std::string out;
                FILE* f = popen(x(l, name, P).c_str(), "r");
                for (int ch; f && (ch = fgetc(f)) != EOF;) out += (char)ch;
                if (f) pclose(f);
                EQ(out, name);
            }
#endif
        writeTextFile(c.settingsPath(), "{}");
    }
    // A project folder must not be able to choose programs to run.
    makeDir((dir + "/evil")); makeDir((dir + "/evil/.nib"));
    writeTextFile(dir + "/evil/.nib/settings.json", "{\"editor.tabSize\": 3, \"terminal.shell\": \"/tmp/x\", \"lint.sbclPath\": \"/tmp/x\", \"notebook.python\": \"/tmp/x\", \"plugins.disabled\": [\"todo\"], \"commands\": {\"run\": \"/tmp/x\"}, \"languages\": {\"python\": {\"servers\": [[\"/tmp/x\"]]}}}");
    c.load(dir + "/evil");
    CHECK(c.problems.size() == 6 && c.settings.pluginsOff.empty() && slashLine(c.settings.commands["run"], "/a/x.py", "x.py", "python")->line == "${python} ${file}" && c.settings.notebookPython.empty() && c.settings.tabSize == 3 && c.settings.shell.empty() && c.settings.sbcl == "sbcl" && c.settings.languages["python"].servers[0][0] == "pyright-langserver");
    writeTextFile(c.keysPath(), "[{\"key\":\"cmd+shift+x\",\"command\":\"a.b\",\"when\":\"x\"},{\"key\":\"" + std::string(sys::kMac ? "cmd+d" : "ctrl+d") + "\",\"command\":\"-editor.action.addSelectionToNextFindMatch\"}]");
    c.load("");
    CHECK(c.bindings.back().command == "a.b" && c.bindings.back().chords[0] == "shift+cmd+x");
    for (auto& b : c.bindings) CHECK(b.command != "editor.action.addSelectionToNextFindMatch");
    CHECK(evalWhen("a && !b || c", {"a"}) && !evalWhen("a && !b || c", {"a", "b"}) && evalWhen("a && !b || c", {"b", "c"}) && evalWhen("", {}));
    EQ(normalizeChord("Shift+Cmd+P"), "shift+cmd+p"); EQ(normalizeChord("cmd++"), "cmd++"); EQ(normalizeChord("cmd+-"), "cmd+-");
}
static std::string rowText(const Row& r) { std::string s; for (auto& c : r) if (c.width) s += c.ch.empty() ? " " : c.ch; while (!s.empty() && s.back() == ' ') s.pop_back(); return s; }
static void testScreen() {
    auto run = [](Screen& s, const std::string& t) { for (char c : t) s.feed(&c, 1); };
    Screen s(10, 3);
    run(s, "hello\r\nw\x1b[31mor\x1b[0mld\r\n1234567890AB");
    EQ(rowText(s.grid[0]), "world"); EQ(rowText(s.grid[1]), "1234567890"); EQ(rowText(s.grid[2]), "AB");
    CHECK(s.history.size() == 1 && s.grid[0][1].fg == 1 && s.grid[0][3].fg == -1);
    run(s, "\x1b[1;1H\x1b[2K漢é\x1b[5G!"); EQ(rowText(s.grid[0]), "漢é !");
    run(s, "\x1b[?1049h\x1b[Halt"); EQ(rowText(s.grid[0]), "alt"); run(s, "\x1b[?1049l"); EQ(rowText(s.grid[0]), "漢é !");
    run(s, "\x1b]0;my title\x07\x1b[6n"); EQ(s.title, "my title"); CHECK(startsWith(s.reply, "\x1b["));
    run(s, "\x1b]0;Administrator: C:\\Program Files\\PowerShell\\7\\pwsh.exe\x07"); EQ(s.title, "pwsh");
    run(s, "\x1b[2;3r\x1b[2;1HA\r\nB\r\nC"); EQ(rowText(s.grid[1]), "BB"); EQ(rowText(s.grid[0]), "漢é !");
    if (!sys::kWindows) {  // lines break again for another width, and nothing gets lost
        Screen w(20, 4);
        run(w, "one\r\nthe quick brown fox jumps\r\n\x1b[41m\xe6\xbc\xa2\xe6\xbc\xa2\x1b[0mx\r\n$ ab");
        auto all = [&] { std::string r; for (int i = 0; i < w.lineTotal(); i++) r += rowText(w.lineAt(i)) + "|"; return r; };
        EQ(all(), "one|the quick brown fox|jumps|\u6f22\u6f22x|$ ab|");
        w.resize(8, 4);
        EQ(all(), "one|the quic|k brown|fox jump|s|\u6f22\u6f22x|$ ab|"); CHECK(w.cx == 4 && rowText(w.grid[w.cy]) == "$ ab");
        w.resize(3, 4); w.resize(60, 6);
        EQ(all(), "one|the quick brown fox jumps|\u6f22\u6f22x|$ ab|||"); CHECK(w.cx == 4 && w.cy == 3);
        run(w, "c"); EQ(rowText(w.grid[3]), "$ abc");
        run(w, "\x1b[?1049h\x1b[Hfull"); w.resize(10, 6); EQ(rowText(w.grid[0]), "full"); run(w, "\x1b[?1049l"); w.resize(60, 6);
        EQ(all(), "one|the quick brown fox jumps|\u6f22\u6f22x|$ abc|||");
    }
    {
        Screen m(300, 20);
        using E = Screen::MouseEvent;
        EQ(m.mouse(E::Press, 0, 4, 2), "");
        run(m, "\x1b[?1000h"); EQ(m.mouse(E::Press, 0, 4, 2), "\x1b[M %#"); EQ(m.mouse(E::Release, 0, 4, 2), "\x1b[M#%#"); EQ(m.mouse(E::Move, 0, 4, 2), ""); EQ(m.mouse(E::Press, 0, 250, 2), "");
        run(m, "\x1b[?1002;1006h"); EQ(m.mouse(E::Press, 2, 250, 2), "\x1b[<2;251;3M"); EQ(m.mouse(E::Release, 2, 4, 99), "\x1b[<2;5;20m"); EQ(m.mouse(E::Move, 0, -3, 2), "\x1b[<32;1;3M"); EQ(m.mouse(E::Move, 3, 4, 2), ""); EQ(m.mouse(E::Press, 65, 4, 2, true, true), "\x1b[<89;5;3M"); EQ(m.mouse(E::Release, 65, 4, 2), "");
        run(m, "\x1b[?1003h"); EQ(m.mouse(E::Move, 3, 4, 2), "\x1b[<35;5;3M");
        run(m, "\x1b[?1006l\x1b[?1015h"); EQ(m.mouse(E::Release, 0, 4, 2), "\x1b[35;5;3M");
        run(m, "\x1b[?1003l"); EQ(m.mouse(E::Press, 0, 4, 2), "");
        run(m, "\x1b[?9h\x1b[?1015l"); EQ(m.mouse(E::Press, 0, 4, 2, true), "\x1b[M %#"); EQ(m.mouse(E::Release, 0, 4, 2), "");
        run(m, "\x1b" "c"); CHECK(!m.mouseMode);
    }
    {
        auto at = [&](Screen& s, int line, int col) { auto k = s.linkAt(line, col); std::string r = k.url; for (auto& p : k.parts) r += " " + std::to_string(p.line) + ":" + std::to_string(p.from) + "-" + std::to_string(p.to); return r; };
        Screen w(30, 8);
        run(w, "see https://a.io/x_(y)?q=1&r=2.\r\n(http://b.io/c), **https://c.io**\r\nhttps:// http://d.io/\xc3\xa9\xe2\x80\x9d x");
        EQ(at(w, 0, 3), ""); EQ(at(w, 0, 4), "https://a.io/x_(y)?q=1&r=2 0:4-30"); EQ(at(w, 0, 29), "https://a.io/x_(y)?q=1&r=2 0:4-30"); EQ(at(w, 1, 0), "");
        EQ(at(w, 9, 3), ""); EQ(at(w, -1, 3), ""); EQ(at(w, 0, 99), "");
        Screen v(40, 6);
        run(v, "(http://b.io/c), **https://c.io** t\r\nhttps:// http://d.io/\xc3\xa9\xe2\x80\x9d x\r\nHTTP://E.io! http://f.io,http://g.io");
        EQ(at(v, 0, 0), ""); EQ(at(v, 0, 1), "http://b.io/c 0:1-14"); EQ(at(v, 0, 14), ""); EQ(at(v, 0, 20), "https://c.io 0:19-31"); EQ(at(v, 0, 31), "");
        EQ(at(v, 1, 2), ""); EQ(at(v, 1, 20), "http://d.io/\xc3\xa9 1:9-22"); EQ(at(v, 1, 22), ""); EQ(at(v, 2, 3), "HTTP://E.io 2:0-11");
        // Over the edge: broken by the terminal, or by the program, with and without a margin
        Screen b(20, 12);
        run(b, "go https://a.io/123456789012345678901234567890 x\r\n");
        EQ(at(b, 1, 3), "https://a.io/123456789012345678901234567890 0:3-20 1:0-20 2:0-6"); EQ(at(b, 2, 5), at(b, 0, 5)); EQ(at(b, 2, 7), "");
        run(b, "\x1b[2J\x1b[H* https://a.io/12345\r\n  6789012345678901\r\n  end of text");
        EQ(at(b, b.history.size() + 1, 4), "https://a.io/123456789012345678901 " + std::to_string(b.history.size()) + ":2-20 " + std::to_string(b.history.size() + 1) + ":2-18");
        run(b, "\x1b[2J\x1b[Hhttps://a.io/1\r\nnext\r\nhttps://a.io/1234567\r\nhttps://b.io");
        EQ(at(b, b.history.size(), 4), "https://a.io/1 " + std::to_string(b.history.size()) + ":0-14"); EQ(at(b, b.history.size() + 1, 1), ""); EQ(at(b, b.history.size() + 2, 1), "https://a.io/1234567 " + std::to_string(b.history.size() + 2) + ":0-20");
        // Links a program marks itself
        Screen o(20, 4);
        run(o, "a \x1b]8;id=1;https://x.io/long\x1b\\\x1b[34mcli\x1b[0mck\x1b]8;;\x07 b");
        EQ(at(o, 0, 2), "https://x.io/long 0:2-7"); EQ(at(o, 0, 6), at(o, 0, 2)); EQ(at(o, 0, 7), ""); CHECK(o.linkAt(0, 2).marked);
        for (int i = 0; i < 6000; i++) run(o, "\x1b]8;;https://y.io/" + std::to_string(i) + "\x07z\x1b]8;;\x07\r\n");
        EQ(at(o, 0, 2), ""); EQ(o.linkAt(o.lineTotal() - 2, 0).url, "https://y.io/5999");
    }
    std::mt19937 rng(1);
    for (int i = 0; i < 400; i++) {  // garbage must never crash or break invariants
        std::string g;
        for (int k = 0; k < 200; k++) { int r = rng() % 6; if (r == 0) g += "\x1b["; else if (r == 1) g += (char)(0x40 + rng() % 0x3f); else if (r == 2) g += (char)('0' + rng() % 12); else if (r == 3) g += (char)rng(); else if (r == 4) g += "漢"; else g += "\n"; }
        s.feed(g.data(), g.size());
        s.resize(2 + rng() % 40, 1 + rng() % 20);
        bool ok = (int)s.grid.size() == s.rows && s.cx >= 0 && s.cx < s.cols && s.cy >= 0 && s.cy < s.rows;
        for (auto& r : s.grid) ok &= (int)r.size() == s.cols;
        for (int l = 0; l < s.lineTotal(); l += 7) for (auto& p : s.linkAt(l, (int)(rng() % 40)).parts) ok &= p.from < p.to;
        CHECK(ok);
    }
}
static void testShell(const std::string& dir) {
    std::string err;
    auto t = Terminal::start(sys::kWindows ? "" : "/bin/sh", dir, 80, 24, err);
    CHECK(t != nullptr);
    if (!t) { printf("%s\n", err.c_str()); return; }
    t->write(sys::kWindows ? "\"$(40+2)-ok\"; $s = $Host.UI.RawUI.WindowSize; \"$($s.Height) $($s.Width)\"; $PWD.Path\r" : "echo $((40+2))-ok; stty size\n");
    auto has = [&](const std::string& w) { for (int i = 0; i < t->screen.lineTotal(); i++) if (endsWith(rowText(t->screen.lineAt(i)), w)) return true; return false; };  // the prompt may come late
    bool ok = pump([&] { return has("42-ok") && has("24 80"); }, sys::kWindows ? 40000 : 5000);
    if (!ok) for (int i = 0; i < t->screen.lineTotal(); i++) if (auto r = rowText(t->screen.lineAt(i)); !r.empty()) printf("| %s\n", r.c_str());
    CHECK(ok);
    t->resize(100, 30);
    t->write(sys::kWindows ? "$s = $Host.UI.RawUI.WindowSize; \"$($s.Height) $($s.Width)\"\r" : "stty size\n");
    CHECK(pump([&] { return has("30 100"); }, 10000));
    t->write(sys::kWindows ? "exit\r" : "exit\n");
    CHECK(pump([&] { return t->exited; }, 10000));
}
static void testTex() {
    auto kinds = [](const char* file, const std::string& text) {
        Document d; d.path = file; d.setText(text); d.detectLang();
        static const char* n = "tKTfs#cCpobkB";
        std::string r;
        for (int l = 0; l < d.lineCount(); l++) {
            std::string row(d.line(l).size(), '.');
            for (auto& t : d.tokens(l)) for (int i = 0; i < t.len; i++) row[t.start + i] = n[(int)t.kind];
            r += row + "\n";
        }
        return r;
    };
    EQ(kinds("a.tex", "\\begin{align}\nx_1 &= \\pi\n\\end{align}\nx_1 % c"), "KKKKKKbTTTTTb\n.o#.oo.CCC\nKKKKbTTTTTb\n....ccc\n");
    EQ(kinds("a.tex", "$a$ \\% \\ref{b:c} \\foo[1]{z}\n\\begin{verbatim}\n$ % \\x\n\\end{verbatim}\n5"), "C.C.oo.ffffbsssb.ffff...b.b\nKKKKKKbTTTTTTTTb\nssssss\nKKKKbTTTTTTTTb\n.\n");
    EQ(kinds("a.bib", "@book{key,\n  title = {A {B}\n c},\n  year = 1984,\n  m = \"x\" # jan\n}"), "KKKKKbfff.\n..kkkkk.o.ssssss\nsss.\n..kkkk.o.####.\n..k.o.sss.o.CCC\nb\n");
    Document b; b.path = "r.bib";
    b.setText("@string{x = \"y\"}\n@book{a,\n title = {T}\n}\n@misc{A, note = {n}}\n@misc{c,\n note = {open}\n\n@misc{d, note = {n}}\n");
    auto g = lintBib(b);
    CHECK(g.size() == 2 && g[0].range.start.line == 4 && g[0].message.find("line 2") != std::string::npos && g[1].range.start.line == 5);
    auto names = [](const std::string& t, bool bib) { std::string r; for (auto& n : texNames(t, bib)) r += n.name + "=" + n.detail + "@" + std::to_string(n.at.start.line) + ":" + std::to_string(n.at.start.col) + ";"; return r; };
    EQ(names("\\section{A}\\label{sec:a}\n% \\label{no}\n\\bibitem{k} Text", false), "sec:a=\\section{A}@0:18;k=Text@2:9;");
    EQ(names("@book{ab+c,\n  title = {The {TeX}book},\n}\n@string{x = 1, y}\n@misc{d, note = 1}", true), "ab+c=The TeXbook@0:6;d=@4:6;");
    CHECK(texArgument("\\ref{a", 6) == TexArg::Label && texArgument("\\citep[p.~1][]{a,b", 18) == TexArg::Cite && texArgument("\\cref*{", 7) == TexArg::Label);
    CHECK(texArgument("\\ref{a} b", 8) == TexArg::None && texArgument("\\textbf{a", 9) == TexArg::None && texArgument("{", 1) == TexArg::None && texArgument("", 0) == TexArg::None && texArgument("\\href{", 6) == TexArg::None);
    auto typed = [](const char* start, const char* keys) { Ed e(start, "latex"); for (const char* k = keys; *k; k++) if (*k == '\n') e->newline(); else e->type(std::string(1, *k)); return e.show(); };
    EQ(typed("|", "\\begin{align}"), "\\begin{align}|\n\\end{align}");
    EQ(typed("  |", "\\begin{align}\nx"), "  \\begin{align}\n      x|\n  \\end{align}");
    EQ(typed("|", "\\begin{align\n"), "\\begin{align}\n    |\n\\end{align}");
    EQ(typed("|", "\\begin{tabular}{cc}\na"), "\\begin{tabular}{cc}\n    a|\n\\end{tabular}");
    EQ(typed("|\n\\end{align}", "\\begin{align}"), "\\begin{align}|\n\\end{align}");
    EQ(typed("|\n% \\end{align}", "\\begin{align}"), "\\begin{align}|\n\\end{align}\n% \\end{align}");
    EQ(typed("% |", "\\begin{align}"), "% \\begin{align}|");
    EQ(typed("|", "\\begin{itemize}\na\nb\n\nc"), "\\begin{itemize}\n    \\item a\n    \\item b\n    c|\n\\end{itemize}");
    EQ(typed("|", "\\[x\\]y"), "\\[x\\]y|");
    EQ(typed("|", "\\[x"), "\\[x|\\]");
    EQ(typed("|", "\\left(x"), "\\left(x|\\right)");
    EQ(typed("|", "\\left(x\\right)y"), "\\left(x\\right)y|");
    EQ(typed("|", "\\left\\{x\\right\\}"), "\\left\\{x\\right\\}|");
    EQ(typed("a \\\\|", "[2pt]"), "a \\\\[2pt]|");
    { Ed e("|", "latex"); for (char k : std::string("\\begin{align}")) e->type(std::string(1, k)); e->undo(); CHECK(e->doc->text().find("\\end") == std::string::npos && e->doc->text().find("\\begin{align}") == 0); }
    {
        Document t; t.path = "a.tex";
        t.setText("a $x$ and \\$5 $$y$$ \\(z\\)\n\\begin{align}\n a &= b % $\n\\end{align}\n\\begin{tikzpicture}\n\\node {$q$};\n\\end{tikzpicture}\n\\begin{tabular}{c}\n$m$ & n\n\\end{tabular}\n\\begin{verbatim}\n$no$\n\\end{verbatim}\n\\includegraphics[width=1cm]{pic}\nstray $ here\n\nplain $w$\n");
        auto at = [&](int l, int c) { auto s = texShotAt(t, {l, c}); return std::to_string(s.kind) + s.source.substr(0, 18); };
        EQ(at(0, 3), "1$x$"); EQ(at(0, 7), "0"); EQ(at(0, 12), "0"); EQ(at(0, 16), "1$$y$$"); EQ(at(0, 22), "1\\(z\\)");
        EQ(at(2, 1), "1\\begin{align}\n a &"); EQ(at(5, 8), "2\\begin{tikzpicture");
        EQ(at(8, 1), "1$m$"); EQ(at(8, 6), "2\\begin{tabular}{c}"); EQ(at(11, 2), "0"); EQ(at(13, 5), "3pic"); EQ(at(14, 9), "0"); EQ(at(16, 7), "1$w$");
    }
    CHECK(texIncludes("\\include{ch/one}", "one.tex") && !texIncludes("\\input{two}", "one.tex"));
    EQ(texPreamble("% \\documentclass{no}\n\\documentclass{a}\n\\newcommand{\\R}{R}\n\\begin{document}x"), "\\documentclass{a}\n\\newcommand{\\R}{R}\n");
    EQ(texSetup("% !TeX program = lualatex\n\\documentclass{a}\\begin{document}", "/x").engine, "lualatex");
    EQ(texSetup("\\documentclass{a}\\usepackage{fontspec}\\begin{document}", "/x").engine, "xelatex");
    EQ(texRootHint("%!TEX root = ../main.tex\n"), "../main.tex");
    { Ed e("|", "latex"); e->type("$"); EQ(e.show(), "$|$"); e->type("x"); e->type("$"); EQ(e.show(), "$x$|"); e->type("'"); EQ(e.show(), "$x$'|"); }
    { Ed e("|", "cpp"); e->type("$"); EQ(e.show(), "$|"); }
    if (sys::canConfine() && !findProgram("pdflatex").empty()) {
        // A document must not be able to run commands or write outside its own temporary folder.
        std::string home = sys::home();
        std::string bad = home + "/nib-tex-test-escape", work = "/tmp";
        sys::removeFile(bad);
        TexShot shot{TexShot::Math, {}, "$x\\immediate\\write18{touch " + bad + "}\\newwrite\\w\\immediate\\openout\\w=" + bad + " \\immediate\\write\\w{x}\\immediate\\closeout\\w$"};
        int left = 0;
        auto run = [&](TexSetup s, TexShot sh, bool pdfWanted, const char* want) {
            left++;
            compileTex(texSource(s, sh, "102030"), s, [&left, pdfWanted, want, e = s.engine](std::string pdf, std::string error) {
                left--;
                if (pdf.empty() == pdfWanted || error.find(want) == std::string::npos) printf("%s: [%s] %s\n", e.c_str(), pdf.c_str(), error.c_str());
                CHECK(pdf.empty() != pdfWanted && error.find(want) != std::string::npos);
            });
        };
        run({"", work, "pdflatex"}, shot, false, "");
        TexShot fine{TexShot::Math, {}, "\\begin{align}\n\n\\zz &= \\label{a} 1\n\\end{align}"};
        run({"\\documentclass{article}\\usepackage[dvipsnames]{xcolor}\\newcommand{\\zz}{z}", work, "pdflatex"}, fine, true, "");
        run({"\\documentclass[tikz,border=2pt]{standalone}\\newcommand{\\zz}{z}", work, "pdflatex"}, fine, true, "");
        run({"\\documentclass{article}\\usepackage{fontspec}\\newcommand{\\zz}{z}", work, "xelatex"}, fine, true, "");
        run({"\\documentclass{article}\\usepackage{fontspec}\\newcommand{\\zz}{z}", work, "lualatex"}, fine, true, "");
        run({"", work, "lualatex"}, {TexShot::Math, {}, "$x\\directlua{os.execute('touch " + bad + "') local f=io.open('" + bad + "','w') if f then f:write('x') f:close() end}$"}, true, "");
        CHECK(pump([&] { return !left; }, 40000));
        CHECK(!fileExists(bad));
        sys::removeFile(bad);
    } else printf("skipped: pdflatex\n");
    if (findProgram("chktex").empty()) { printf("skipped: chktex is not installed\n"); return; }
    std::vector<Diagnostic> got; bool done = false;
    std::string text = "\t\\textbf{\"a\"} \\ldots\nb {\n";
    lintTex("chktex", text, [&](auto d, auto) { got = d; done = true; });
    CHECK(pump([&] { return done; }, 10000));
    Document d; d.setText(text);
    std::string all;
    for (auto& x : got) all += d.slice(x.range) + "@" + std::to_string(x.range.start.line) + (x.severity == Severity::Error ? "E;" : "i;");
    if (all.find("\"@0i;") == std::string::npos || all.find("{@1E;") == std::string::npos) printf("tex: %s\n", all.c_str());
    CHECK(all.find("\"@0i;") != std::string::npos && all.find("{@1E;") != std::string::npos);
}
static void testFormulas() {
    auto end = [](const char* t) { return std::to_string((int)formulaEnd(t, 0)); };
    EQ(end("$x$ y"), "3"); EQ(end("$5 and $6"), "-1"); EQ(end("$ x$"), "-1"); EQ(end("$x $"), "-1"); EQ(end("$a\\$b$"), "6"); EQ(end("$$x$$"), "5"); EQ(end("$$ x\n$$ y"), "7"); EQ(end("$$$$"), "-1"); EQ(end("$"), "-1"); EQ(end("$$"), "-1"); EQ(end("$a\\"), "-1"); EQ(end("$6, and `$x`"), "-1");
    CHECK(formulaBlock("\\begin{align*}") && formulaBlock("\\begin{equation}") && !formulaBlock("\\begin{itemize}") && !formulaBlock("\\begin{") && !formulaBlock("x"));
    EQ(formulaSource("x", false), "$x\n$");
    EQ(formulaSource("x \\label{a} \\nonumber", true), "$\\displaystyle x\n$");
    EQ(formulaSource("\\begin{align*}\na &= b \\tag{2}\n\n\\end{align*}", true), "$\\displaystyle \\begin{aligned}\na &= b \\qquad\\text{(2)}\n\\end{aligned}\n$");
    EQ(formulaSource("\\begin{equation}x\\end{equation}", true), "$\\displaystyle x\n$");
    EQ(formulaSource("a\\\\b", true), "$\\displaystyle \\begin{gathered}a\\\\b\\end{gathered}\n$");
    EQ(formulaSource("α", false), "$\\ensuremath{\\alpha}\n$");
    for (auto* bad : {"{x", "x}", "", " \n ", "\\begin{align", "\\newcommand{\\R}{\\mathbb{R}}"}) EQ(formulaSource(bad, true), "");
    EQ(formulaCommands("a \\newcommand{\\R}{\\mathbb{R}} b \\def\\v#1{x#1} \\newcommand{\\open}{"), "\\providecommand{\\R}{}\\renewcommand{\\R}{\\mathbb{R}}\n\\def\\v#1{x#1}\n");
    EQ(formulaCommands("\\DeclareMathOperator*{\\argmin}{arg\\,min}"), "\\providecommand{\\argmin}{}\\renewcommand{\\argmin}{\\operatorname*{arg\\,min}}\n");
    Document d; d.path = "a.md";
    d.setText("It is $x$ and `$y$` \\$ $z$\n\n```\n$no$\n```\n$$\na\n\nb\n$$\nthen $q\nr$\n\\begin{align}\nk\n\\end{align}\n");
    auto at = [&](int l, int c) { auto f = formulaAt(d, {l, c}); return f.source.empty() ? std::string("-") : f.source + std::to_string(f.range.start.line) + ":" + std::to_string(f.range.start.col) + "-" + std::to_string(f.range.end.line) + ":" + std::to_string(f.range.end.col); };
    EQ(at(0, 2), "-"); EQ(at(0, 7), "$x\n$0:6-0:9"); EQ(at(0, 16), "-"); EQ(at(0, 24), "$z\n$0:23-0:26"); EQ(at(3, 2), "-");
    EQ(at(8, 0), "$\\displaystyle a\nb\n$5:0-9:2"); EQ(at(11, 0), "$q\nr\n$10:5-11:2"); EQ(at(13, 0), "$\\displaystyle \\begin{aligned}\nk\n\\end{aligned}\n$12:0-14:11");
    // Nothing one can type may stop it.
    std::mt19937 rnd(7);
    const char* bits[] = {"$", "$$", "\\", "{", "}", "\\begin{align}", "\\end{align}", "\n", "\n\n", "`", "```", "a", " ", "%", "α", "\\newcommand{\\a}", "\\tag", "[", "\\def\\b"};
    for (int i = 0; i < 3000; i++) {
        std::string t;
        for (int k = rnd() % 14; k >= 0; k--) t += bits[rnd() % std::size(bits)];
        formulaSource(t, i & 1); formulaCommands(t);
        for (size_t k = 0; k < t.size(); k++) if (t[k] == '$') formulaEnd(t, k);
        d.setText(t);
        for (int l = 0; l < d.lineCount(); l++) for (int c = 0; c <= (int)d.line(l).size(); c++) formulaAt(d, {l, c});
    }
    if (!sys::canConfine() || findProgram("pdflatex").empty()) { printf("skipped: pdflatex\n"); return; }
    bool done = false;
    compileFormulas({"$x\n$", "$\\nosuch\n$", "$\\R\n$", "$\\frac{1}{2}\n$"}, "\\newcommand{\\R}{\\mathbb{R}}\n", [&](auto pdf, auto pages) {
        done = true;
        CHECK(pdf && startsWith(*pdf, "%PDF"));
        CHECK(pages.size() == 4);
        CHECK(pages[0].error.empty() && pages[0].w > 5 && pages[0].w < 6.5f && pages[0].down == 0 && pages[0].page == 1);
        EQ(pages[1].error, "Undefined control sequence.");
        CHECK(pages[2].error.empty() && pages[3].error.empty() && pages[3].down > 2 && pages[3].page == 4);
    });
    CHECK(pump([&] { return done; }, 20000));
}
static void testLisp() {
    std::string text = "(defun add (a b)\n  (let ((unused 1))\n    (+ a c)))\n\n; ü comment\n(defun g ()\n  (add 1)\n  (nope 2))\n";
    std::vector<Diagnostic> got; bool done = false; std::string err;
    lintLisp("sbcl", RES "/lint/lint.lisp", text, [&](auto d, auto e) { got = d; err = e; done = true; });
    CHECK(pump([&] { return done; }, 15000));
    EQ(err, "");
    Document d; d.setText(text);
    std::string all;
    for (auto& g : got) all += d.slice(g.range) + "@" + std::to_string(g.range.start.line) + ";";
    for (const char* w : {"unused@1;", "c@2;", "(add 1)@6;", "nope@7;", "b@0;"}) { if (all.find(w) == std::string::npos) printf("lisp: %s\n", all.c_str()); CHECK(all.find(w) != std::string::npos); }
    done = false;
    text = "(defun ok () 1)\n\n(defun bad (x)\n  (+ x 1)\n\n(defun h () 2)\n";
    lintLisp("sbcl", RES "/lint/lint.lisp", text, [&](auto d, auto) { got = d; done = true; });
    CHECK(pump([&] { return done; }, 15000));
    CHECK(got.size() == 1 && got[0].range.start.line == 2);
}
static void testLsp(const std::string& dir, const std::string& only) {
    LspFramer f;
    CHECK(f.feed("Content-Length: 2\r\n\r\n{", 22).empty());
    CHECK(f.feed("}Content-Length: 4\r\n\r\nnull", 26).size() == 2);
    EQ(uriToPath(pathToUri("/a b/ü#?.c")), "/a b/ü#?.c");
    struct T { std::vector<std::string> cmd; std::string file, lang, text, want; Pos at; };
    for (auto& t : std::vector<T>{
             {{"clangd", "--clang-tidy"}, "a.cpp", "cpp", "#include <string>\nint main() {\n  std::string s;\n  int x = \"no\";\n  s.\n}\n", "annot initialize", {4, 4}},
             {{"pyright-langserver", "--stdio"}, "a.py", "python", "import os\nx: int = 'a'\nos.\n", "not assignable", {2, 3}},
             {{"ruff", "server"}, "b.py", "python", "import os\n", "imported but unused", {-1, 0}}}) {
        if (t.cmd[0] != only) continue;
        if (findProgram(t.cmd[0]).empty()) { printf("skipped: %s is not installed\n", t.cmd[0].c_str()); continue; }
        std::string path = dir + "/" + t.file, err, msgs;
        writeTextFile(path, t.text);
        Document d; d.setText(t.text);
        auto c = std::make_shared<LspClient>(t.cmd[0], t.cmd, dir);
        c->onDiagnostics = [&](auto&, int, auto list) { msgs.clear(); for (auto& x : parseDiagnostics(d, list, "")) msgs += x.message + "\n"; };
        CHECK(c->start(err));
        c->openDoc(path, t.lang, t.text);
        bool ok = pump([&] { return msgs.find(t.want) != std::string::npos; }, 25000);
        if (!ok) printf("%s said: %s\n", t.cmd[0].c_str(), msgs.c_str());
        CHECK(ok);
        if (t.at.line >= 0) {
            size_t n = 0; bool done = false;
            c->request("textDocument/completion", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}})}, {"position", lspPos(d, t.at)}}), [&](const Json& r, const std::string&) { n = r.isArray() ? r.a.size() : r["items"].a.size(); done = true; });
            CHECK(pump([&] { return done; }, 20000) && n > 5);
        }
        c->shutdown();
    }
}
static void benchmark() {
    std::string big;
    for (int i = 0; i < 1000000; i++) big += "    auto value = compute(\"text\", 42); // note\n";
    auto t = std::chrono::steady_clock::now();
    auto d = std::make_shared<Document>();
    d->setText(big);
    d->lang = langById("cpp");
    double load = msSince(t);
    t = std::chrono::steady_clock::now();
    d->tokens(d->lineCount() - 1);
    double lex = msSince(t);
    Editor e(d);
    e.setCursor({500000, 4});
    t = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; i++) e.type("x");
    double type = msSince(t) / 100;
    t = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) e.newline();
    double nl = msSince(t) / 20;
    t = std::chrono::steady_clock::now();
    size_t n = e.findAll(Finder("compute", {}), 2000000).size();
    printf("1M lines (%zu MB): load %.0f ms, highlight all %.0f ms, keystroke %.3f ms, newline %.2f ms, find %zu hits %.0f ms\n", big.size() >> 20, load, lex, type, nl, n, msSince(t));
}
// Every system brings its own matcher; the same patterns have to work with all of them
static void testPatterns() {
    auto found = [](const char* pattern, const char* text) {
        std::string error;
        sys::Regex re(pattern, true, error);
        std::vector<std::pair<int, int>> groups;
        if (!error.empty()) return "! " + error;
        return re.find(text, 0, groups) ? std::string(text).substr(groups[0].first, groups[0].second - groups[0].first) : std::string("-");
    };
    static const char* const cases[][3] = {
        {"\\d+", "ab 42", "42"}, {"[\\d.]+", "v 1.25", "1.25"}, {"\\D+", "12ab", "ab"}, {"\\w+", "+a_1-", "a_1"}, {"[\\w-]+", "+a-b+", "a-b"}, {"[^\\s]+", " \tx y", "x"}, {"\\bfor\\b", "before for", "for"},
        {"a\\tb", "a\tb", "a\tb"}, {"[^\\]]+", "]ab]", "ab"}, {"[\\]x]+", "a]x", "]x"}, {"[a\\-z]+", "b-a", "-a"}, {"\\[(\\w+)\\]", "x[ab]", "[ab]"}, {"(a|b)+c", "xabac", "abac"}, {"[[:digit:]]{2}", "a123", "12"}, {"[x^]+", "a^x", "^x"}, {"[a-c]+", "xabd", "ab"}, {"\\[[^\\[\\]]*\\]", "a[b][c]", "[b]"},
    };
    for (auto& c : cases) {
        CHECK(found(c[0], c[1]) == c[2]);
        if (found(c[0], c[1]) != c[2]) printf("%s in \"%s\": %s\n", c[0], c[1], found(c[0], c[1]).c_str());
    }
    CHECK(found("[a", "a")[0] == '!');
}
// Programs behind launcher scripts, as npm installs them. Nothing from the current folder may start instead.
// Draws the lanes with letters, so that a test can compare them
static std::string lanesText(const std::vector<std::pair<std::string, std::string>>& commits, bool more = false) {
    std::vector<GraphCommit> all;
    for (auto& [name, parents] : commits) {
        GraphCommit c;
        c.hash = name;
        for (auto& p : split(parents, ' ')) if (!p.empty()) c.parents.push_back(p);
        all.push_back(c);
    }
    auto l = layLanes(all, more);
    std::string r;
    for (size_t i = 0, k = 0; i < all.size(); i++) {
        r += all[i].hash + std::to_string(l.lane[i]);
        for (; k < l.lines.size() && l.lines[k].row == (int)i; k++) r += " " + std::to_string(l.lines[k].from) + ">" + std::to_string(l.lines[k].to);
        r += "\n";
        CHECK(l.lane[i] < l.count);
    }
    return r;
}
static void testGraph() {
    EQ(lanesText({{"c", "b"}, {"b", "a"}, {"a", ""}}), "c0 0>0\nb0 0>0\na0\n");
    // A branch that was merged, and one that was not
    EQ(lanesText({{"m", "b x"}, {"x", "a"}, {"b", "a"}, {"a", ""}}), "m0 0>0 0>1\nx1 0>0 1>1\nb0 1>0 0>0\na0\n");
    EQ(lanesText({{"b", "a"}, {"x", "a"}, {"a", ""}}), "b0 0>0\nx1 0>0 1>0\na0\n");
    // Merging what another line already leads to
    EQ(lanesText({{"x", "a"}, {"m", "b a"}, {"b", "a"}, {"a", ""}}), "x0 0>0\nm1 0>0 1>1 1>0\nb1 0>0 1>0\na0\n");
    // Commits that are not in the list
    EQ(lanesText({{"b", "a"}}), "b0\n");
    EQ(lanesText({{"b", "a"}}, true), "b0 0>0\n");
    EQ(lanesText({{"a", ""}, {"b", "a"}}), "a0\nb0\n");
    std::string h(40, 'a'), p(40, 'b');
    auto g = parseGraph("\x1e" + h + "\x1f" + p + " " + h + "\x1f" "Ada\x1f" "ada@example.com\x1f" "12\x1f" "Say: hello\x1f\n\x1e" "bad\x1f\x1f\x1f\x1f\x1f\x1f\n");
    CHECK(g.size() == 1 && g[0].parents.size() == 2 && g[0].subject == "Say: hello" && g[0].time == 12);
    // Whatever the history looks like, every line has to end where the next one begins.
    std::mt19937 rng(5);
    for (int k = 0; k < 300; k++) {
        std::vector<GraphCommit> all(1 + rng() % 60);
        for (size_t i = 0; i < all.size(); i++) {
            all[i].hash = std::to_string(i);
            for (int n = rng() % 3; n > 0 && i + 1 < all.size(); n--) {
                std::string to = std::to_string(i + 1 + rng() % std::min<size_t>(12, all.size() - i - 1));
                if (std::find(all[i].parents.begin(), all[i].parents.end(), to) == all[i].parents.end()) all[i].parents.push_back(to);
            }
        }
        auto l = layLanes(all, false);
        std::vector<std::set<int>> in(all.size() + 1), out(all.size());
        for (auto& x : l.lines) { out[x.row].insert(x.from); in[x.row + 1].insert(x.to); }
        for (size_t i = 0; i < all.size(); i++) {
            auto on = in[i];
            on.erase(l.lane[i]);
            auto off = out[i];
            SAME(off.erase(l.lane[i]) > 0, !all[i].parents.empty());
            CHECK(on == off);
            bool child = false;
            for (size_t c = 0; c < i; c++) child |= std::find(all[c].parents.begin(), all[c].parents.end(), all[i].hash) != all[c].parents.end();
            SAME(in[i].count(l.lane[i]) > 0, child);
        }
    }
}
static void testMerge() {
    using L = std::vector<std::string>;
    const L base = {"top", "one", "x", "two", "end"}, ours = {"top", "fresh", "one", "ours", "two", "end"}, theirs = {"top", "one", "theirs", "more", "two", "last", "end"};
    L now = {"top", "fresh", "one", "<<<<<<< HEAD", "ours", "||||||| base", "x", "=======", "theirs", "more", ">>>>>>> other", "two", "last", "end"};
    auto all = findConflicts(now);
    CHECK(all.size() == 1 && all[0].ours == L{"ours"} && all[0].theirs == (L{"theirs", "more"}) && all[0].ourName == "HEAD" && all[0].theirName == "other");
    Merge m(now);
    std::string rows;
    for (auto& r : mergeRows(ours, theirs, base, now, m)) rows += (r.left < 0 ? "-" : ours[r.left] + (r.leftNew ? "*" : "")) + "|" + (r.right < 0 ? "-" : theirs[r.right] + (r.rightNew ? "*" : "")) + (r.part < 0 ? "" : " #" + std::to_string(r.part)) + "\n";
    EQ(rows, "top|top\nfresh*|-\none|one\nours*|theirs* #0\n-|more* #0\ntwo|two\n-|last*\nend|end\n");
    // Edits like the editor reports them: whole lines, one more than needed
    auto edit = [&](int a, int b, L put) {
        put.push_back(now[b]);
        m.changed(now, a, b - a + 1, put);
        now.erase(now.begin() + a, now.begin() + b + 1);
        now.insert(now.begin() + a, put.begin(), put.end());
        m.settle(now);
    };
    auto take = [&](bool right) { edit(m.parts[0].start, m.parts[0].end, m.chosen(0, right)); return m.parts[0].state; };
    SAME(m.parts[0].state, (unsigned)Merge::Open);
    SAME(take(false), (unsigned)Merge::Left); SAME(m.open(), 0);
    SAME(take(true), (unsigned)(Merge::Left | Merge::Right));
    CHECK(now == (L{"top", "fresh", "one", "ours", "theirs", "more", "two", "last", "end"}));
    SAME(take(false), (unsigned)Merge::Right);
    SAME(take(false), (unsigned)(Merge::Left | Merge::Right | Merge::Swapped));
    SAME(take(true), (unsigned)Merge::Left);
    edit(4, 4, {"theirs", "more"});  // as redo does it
    SAME(m.parts[0].state, (unsigned)(Merge::Left | Merge::Right));
    edit(0, 0, {"above"}); edit(1, 2, {});
    CHECK(m.parts[0].start == 3 && m.parts[0].end == 6 && m.parts[0].state == (Merge::Left | Merge::Right));
    edit(3, 3, {"beside"});
    CHECK(m.parts[0].start == 4 && m.parts[0].state == (Merge::Left | Merge::Right));
    edit(5, 6, {"by hand"});
    SAME(m.parts[0].state, (unsigned)Merge::Edited);
    SAME(take(true), (unsigned)Merge::Right);
    SAME(take(true), (unsigned)Merge::Open); SAME(m.open(), 1);
    // A side that says nothing
    now = {"a", "<<<<<<< HEAD", "=======", "b", ">>>>>>> x", "c"};
    m = Merge(now);
    SAME(take(false), (unsigned)Merge::Left); CHECK(now == (L{"a", "c"}));
    edit(1, 1, {"<<<<<<< HEAD", "=======", "b", ">>>>>>> x"});  // undo
    SAME(m.parts[0].state, (unsigned)Merge::Open); SAME(m.parts[0].end, 5);
    SAME(take(true), (unsigned)Merge::Right); CHECK(now == (L{"a", "b", "c"}));
    // Many edits: the lines of the parts stay in order, and taking a side always works.
    std::mt19937 rng(9);
    for (int k = 0; k < 400; k++) {
        now = {"s"};
        for (int i = 0, n = 1 + rng() % 4; i < n; i++) {
            for (int j = rng() % 3; j > 0; j--) now.push_back("c" + std::to_string(rng() % 3));
            now.push_back("<<<<<<< a"); for (int j = rng() % 3; j > 0; j--) now.push_back("o" + std::to_string(rng() % 3));
            now.push_back("======="); for (int j = rng() % 3; j > 0; j--) now.push_back("t" + std::to_string(rng() % 3));
            now.push_back(">>>>>>> b"); now.push_back("k" + std::to_string(i));
        }
        now.push_back("e");
        m = Merge(now);
        for (int step = 0; step < 12; step++) {
            if (rng() % 3 == 0) {
                int a = rng() % now.size(), b = std::min<int>(a + rng() % 3, now.size() - 1);
                L put; for (int j = rng() % 3; j > 0; j--) put.push_back("n");
                edit(a, b, put);
            } else {
                int i = rng() % m.parts.size();
                const bool right = rng() % 2;
                const L want = m.chosen(i, right);
                const int at = m.parts[i].start;
                if (m.parts[i].end >= (int)now.size()) continue;
                edit(at, m.parts[i].end, want);
                CHECK(std::equal(want.begin(), want.end(), now.begin() + at));
            }
            int low = 0;
            for (auto& p : m.parts) { CHECK(p.start >= low && p.end >= p.start && p.end <= (int)now.size()); low = p.end; }
            L a, b;
            for (int j = rng() % 9; j > 0; j--) a.push_back("c" + std::to_string(rng() % 3));
            for (int j = rng() % 9; j > 0; j--) b.push_back("c" + std::to_string(rng() % 3));
            int x = 0, y = 0;
            for (auto& r : mergeRows(a, b, now, now, m)) { if (r.left >= 0) SAME(r.left, x++); if (r.right >= 0) SAME(r.right, y++); }
            SAME(x, (int)a.size()); SAME(y, (int)b.size());
        }
    }
}
static void testPrograms(const std::string& dir) {
    if (!sys::kWindows) return;
    std::string tools = dir + "/to ols", project = dir + "/pro ject", out;
    makeDir(tools); makeDir(project);
    writeTextFile(tools + "/hello.cmd", "@echo off\r\necho %1 %2 %NIB_TEST%\r\nhelper\r\n");
    writeTextFile(project + "/helper.cmd", "@echo TRAP\r\n");
    auto run = [&](std::vector<std::string> argv) { bool done = false; int code = 0; runAsync(argv, project, "", [&](int c, std::string o) { code = c; out = o; done = true; }, 20000, true); CHECK(pump([&] { return done; }, 25000)); return code; };
    run({"NIB_TEST=set", tools + "/hello", "a b & echo c", "d\\"});
    if (out.find("\"a b & echo c\" \"d\\\\\" set") == std::string::npos || out.find("TRAP") != std::string::npos) printf("launcher: %s\n", out.c_str());
    CHECK(out.find("\"a b & echo c\" \"d\\\\\" set") != std::string::npos && out.find("TRAP") == std::string::npos);
    CHECK(run({tools + "/hello", "%PATH%"}) == -1 && run({tools + "/hello", "\"&calc"}) == -1);
    CHECK(run({"cmd", "/c", "exit 7"}) == 7 && run({"no-such-program"}) == -1);
    auto began = std::chrono::steady_clock::now();
    bool done = false; int code = 0;
    runAsync({"cmd", "/c", "ping -n 20 127.0.0.1"}, project, "", [&](int c, std::string) { code = c; done = true; }, 1000);
    CHECK(pump([&] { return done; }, 15000) && code == -2 && msSince(began) < 8000);
}
static void testInbox(const std::string& dir) {
    std::string state = dir + "/inbox state", err;
    sys::makeFolders(state + "/windows/999999999");  // of a window that is gone
    writeTextFile(state + "/windows/999999999/used", "");
    {
        Inbox box(state);
        CHECK(!isDir(state + "/windows/999999999"));
        CHECK(Inbox::alive(box.folder()));
        CHECK(Inbox::all(state) == std::vector<std::string>{box.folder()});
        std::string a = Inbox::post(box.folder(), {{"/a b/\xc3\xbc \"q\".txt", "/c"}, false, true}, err), b = Inbox::post(box.folder(), {{"/d"}, true, false}, err);
        CHECK(!a.empty() && !b.empty() && fileExists(a + ".json"));
        auto got = box.take();
        CHECK(got.size() == 2);
        if (got.size() == 2) {
            CHECK(got[0].second.paths == (std::vector<std::string>{"/a b/\xc3\xbc \"q\".txt", "/c"}) && got[0].second.front && !got[0].second.wait);
            CHECK(got[1].second.wait && !got[1].second.front);
            CHECK(!fileExists(a + ".json") && !fileExists(a + ".open") && fileExists(b + ".open") && box.take().empty());
            box.done(got[1].first);
            CHECK(!fileExists(b + ".open"));
        }
        writeTextFile(box.folder() + "/1.json", "{broken");
        got = box.take();
        CHECK(got.size() == 1 && got[0].second.paths.empty() && box.take().empty());
    }
    {  // something holds the request, like a virus scanner on Windows. It counts once, and the sender still waits
        Inbox box(state);
        const std::string held = Inbox::post(box.folder(), {{"/e"}, true, false}, err);
#ifdef _WIN32
        auto hold = std::make_unique<std::ifstream>(std::filesystem::path(held + ".json"));
#elif defined(__APPLE__)
        chflags((held + ".json").c_str(), UF_IMMUTABLE);
#endif
        auto got = box.take();
        CHECK(got.size() == 1 && got[0].second.wait && fileExists(held + ".open"));
        CHECK(box.take().empty());
#ifdef _WIN32
        CHECK(fileExists(held + ".json"));
        hold.reset();
#elif defined(__APPLE__)
        CHECK(fileExists(held + ".json"));
        chflags((held + ".json").c_str(), 0);
#endif
        CHECK(box.take().empty() && !fileExists(held + ".json") && fileExists(held + ".open"));
        if (!got.empty()) box.done(got[0].first);
        CHECK(!fileExists(held + ".open"));
    }
    CHECK(Inbox::all(state).empty() && sys::entries(state + "/windows").empty());
    if (sys::kWindows) return;
    // The link for other terminals: made, renewed, and never in place of something else
    std::string bin = dir + "/links", app = dir + "/Nib.app/Contents/Helpers", said;
    sys::makeFolders(bin);
    sys::makeFolders(app);
    writeTextFile(app + "/nib", "x");
    CHECK(sys::addCommand(app + "/nib", said, {dir + "/missing", bin}) && readTextFile(bin + "/nib") == "x");
    CHECK(sys::addCommand(app + "/nib", said, {bin}));
    sys::removeFile(bin + "/nib");
    writeTextFile(bin + "/nib", "other");
    CHECK(!sys::addCommand(app + "/nib", said, {bin}) && readTextFile(bin + "/nib") == "other");
    CHECK(!sys::addCommand("/Volumes/Nib/Nib.app/Contents/Helpers/nib", said, {bin}));
}
// ---- plugins
extern "C" { NIB_PLUGIN(editorconfig); NIB_PLUGIN(bookmarks); NIB_PLUGIN(todo); }
static std::mutex seenLock;
static std::string seenText, seenTokens, seenLog;
static bool seenSame = true;
static std::vector<std::string> own;  // built from the changes alone
static std::string readLines(NibDoc d, int line, int count) {
    std::string s(nib_text(d, line, count, nullptr, 0), 0);
    if (nib_text(d, line, count, s.data(), (uint32_t)s.size()) != s.size()) seenSame = false;
    return s;
}
static int32_t testPlugin(const NibEvent* e, const char*) {
    std::lock_guard l(seenLock);
    if (e->kind == NIB_DOC_OPEN) own = split(readLines(e->doc, 0, nib_lines(e->doc)), '\n');
    if (e->kind == NIB_DOC_CHANGE) {
        int a = e->range.start.line, z = e->range.end.line;
        own.erase(own.begin() + a, own.begin() + a + e->a);
        auto fresh = split(readLines(e->doc, a, z - a), '\n');
        own.insert(own.begin() + a, fresh.begin(), fresh.end());
        if (e->revision != nib_revision(e->doc)) seenSame = false;
    }
    if (e->kind == NIB_DOC_OPEN || e->kind == NIB_DOC_CHANGE || e->kind == NIB_DOC_SAVED) {
        seenText = readLines(e->doc, 0, nib_lines(e->doc));
        std::string joined;
        for (size_t i = 0; i < own.size(); i++) joined += (i ? "\n" : "") + own[i];
        if (joined != seenText) seenSame = false;
    }
    if (e->kind == NIB_DOC_SAVED) {
        std::vector<NibToken> t(nib_tokens(e->doc, 0, 1 << 30, nullptr, 0));
        nib_tokens(e->doc, 0, 1 << 30, t.data(), (uint32_t)t.size());
        seenTokens.clear();
        for (auto& x : t) seenTokens += std::to_string(x.line) + ":" + std::to_string(x.byte) + "+" + std::to_string(x.size) + "=" + std::to_string(x.kind) + " ";
    }
    if (e->kind == NIB_COMMAND && e->id == 0) {  // an edit, and marks for a version that is old when they arrive
        NibEdit x[2] = {{{{0, 0}, {0, 0}}, {0, 3}}, {{{1, 0}, {1, 1}}, {3, 0}}};
        nib_edit(e->doc, e->revision, x, 2, "new", 3);
        nib_edit(e->doc, e->revision, x, 2, "new", 3);  // refused: the first one changed the file
        NibEdit wrong = {{{90, 0}, {90, 5}}, {0, 1}};
        nib_edit(e->doc, e->revision + 1, &wrong, 1, "x", 1);
    }
    if (e->kind == NIB_COMMAND && e->id == 1) {
        NibMark m[] = {{{{2, 1}, {2, 3}}, NIB_MARK_BACK, NIB_ERROR, {0, 0}}, {{{3, 0}, {3, 0}}, NIB_MARK_GUTTER, NIB_ACCENT, {0, 0}}, {{{2, 0}, {900, 9}}, 77, 0, {0, 0}}, {{{1, 0}, {3, 1}}, NIB_MARK_UNDERLINE, 99, {0, 0}}, {{{4, 2}, {5, 1}}, NIB_MARK_UNDERLINE, NIB_TEXT, {0, 0}}};
        nib_marks(e->doc, e->revision, 0, 0, 100, m, 5, "", 0);
        char b[64];
        auto say = [&](const char* what, int n) { seenLog += std::string(what) + "=" + (n < 0 ? "no" : std::string(b, std::min<size_t>(n, sizeof b))) + ";"; };
        say("setting", nib_setting("test.size", 9, b, 64));
        say("foreign", nib_setting("editor.x", 8, b, 64));
        std::string in(64, 0);
        in.resize(nib_info(0, NIB_INFO_FOLDER, in.data(), 0));
        nib_info(0, NIB_INFO_FOLDER, in.data(), (uint32_t)in.size());
        for (std::string p : {in + "/in.txt", in + "/../out.txt", dirName(in) + "/out.txt", in + "/link.txt", dirName(in) + "/named"}) say("read", nib_read(p.data(), (uint32_t)p.size(), b, 64));
        nib_store("k", 1, "v\n\"", 3);
        say("stored", nib_stored("k", 1, b, 64));
        nib_timer(20);
    }
    if (e->kind == NIB_TIMER) seenLog += "timer;";
    if (e->kind == NIB_STOP) seenLog += "stop;";
    return 0;
}
static void testFolding() {
    auto ends = [](const char* name, const std::string& text) {
        auto d = Document::fromText(name, text);
        std::string s;
        auto v = foldEnds(*d);
        for (int i = 0; i < (int)v.size(); i++) if (v[i] > i) s += std::to_string(i) + "-" + std::to_string(v[i]) + " ";
        return s;
    };
    EQ(ends("/a.cpp", "int f() {\n  if (a) {\n    b;\n  } else {\n    c;\n  }\n}\nint g()\n{\n  x;\n}\n"), "0-5 1-2 3-4 8-9 ");
    EQ(ends("/a.cpp", "f(a,\n  b,\n  c);\nif (a &&\n    b) {\n  c;\n}\nauto s = \"{\";\nx;\n// {\n"), "0-2 3-5 4-5 ");
    EQ(ends("/a.cpp", "// one\n// two\n// three\nint a;\n// x\n// y\nint b;\n#pragma region R\nint c;\nint d;\n#pragma endregion\n"), "0-2 7-10 ");
    EQ(ends("/a.py", "class A:\n    def f(self,\n          b):\n        x\n\n        y\n\n    z = {\n        1: 2,\n    }\n\nq\n# region a\nr\n# endregion\n"), "0-9 1-5 7-8 12-14 ");
    EQ(ends("/a.lisp", "(defun f (x)\n  (let ((y x))\n    (+ y 1)))\n\n(g)\n"), "0-2 1-2 ");
    EQ(ends("/a.md", "# A\ntext\n\n## B\n```sh\n# no\nx\n```\n\n# C\nend\n"), "0-7 3-7 4-6 9-10 ");
    EQ(ends("/a.tex", "\\begin{document}\n\\section{A}\ntext\n\\begin{itemize}\n\\item x\n\\end{itemize}\n\\section{B}\nmore\n\\end{document}\n"), "0-7 1-5 3-4 6-7 ");
    EQ(ends("/a.json", "{\n  \"a\": [\n    1\n  ],\n  \"b\": {}\n}"), "0-4 1-2 ");
    EQ(ends("/a.cpp", ""), ""); EQ(ends("/a.cpp", "}\n)\n{"), "");

    auto d = Document::fromText("/a.cpp", "int f() {\n  if (a) {\n    b;\n  }\n  c;\n}\nint g() {\n  x;\n}\nend");
    Editor e(d);
    auto closed = [&] { std::string s; for (auto& f : e.folds()) s += std::to_string(f.from) + "-" + std::to_string(f.to) + " "; return s; };
    auto rows = [&] { return e.wrap.top(d->lineCount()); };
    e.setCursor({2, 4}); e.fold(Editor::FoldHere); EQ(closed(), "1-2 "); CHECK(e.main().head == (Pos{1, 10})); CHECK(rows() == 9);
    e.fold(Editor::FoldHere); EQ(closed(), "0-4 1-2 "); CHECK(rows() == 6); CHECK(e.main().head.line == 0);
    e.move(Editor::Line, 1, false); CHECK(e.main().head.line == 5); e.move(Editor::Char, -1, false); CHECK(e.main().head == (Pos{5, 0}) || e.main().head.line == 0);
    e.setCursor({0, 9}); e.move(Editor::Char, 1, false); CHECK(e.main().head == (Pos{5, 0})); e.move(Editor::Char, -1, false); CHECK(e.main().head == (Pos{0, 9}));
    e.fold(Editor::UnfoldHere); EQ(closed(), "1-2 "); e.fold(Editor::FoldAll); EQ(closed(), "0-4 1-2 6-7 "); CHECK(rows() == 5);
    // As one line: down over another part, copied and deleted
    e.setCursor({6, 0}); e.moveLines(-1); EQ(d->line(5), "int g() {"); EQ(closed(), "0-4 1-2 5-6 "); e.undo();
    e.fold(Editor::UnfoldAll); CHECK(rows() == 10); e.foldLine(6, true); e.setCursor({6, 3}); bool whole = false; EQ(e.copyText(whole), "int g() {\n  x;\n"); CHECK(whole);
    e.deleteLines(); EQ(d->text(), "int f() {\n  if (a) {\n    b;\n  }\n  c;\n}\n}\nend"); EQ(closed(), ""); e.undo();
    // Edits above move it, on its edge they open it
    e.fold(Editor::UnfoldAll); e.foldLine(6, true); e.setCursor({0, 0}); e.type("// a"); e.newline(); EQ(closed(), "7-8 "); e.setCursor({7, 0}); e.newline(); EQ(closed(), "8-9 "); e.setCursor({8, 2}); e.type("z"); EQ(closed(), "8-9 "); e.setCursor({8, (int)d->line(8).size()}); e.newline(); EQ(closed(), "");
    e.foldLine(1, true); e.setCursor({3, 0}); CHECK(e.openFolds() && e.folds().empty() && !e.openFolds());
    e.fold(Editor::UnfoldAll); e.setCursor({d->lineCount() - 1, 0}); e.foldLevel(2); CHECK(e.folds().size() == 1); e.foldLevel(1); CHECK(e.folds().size() >= 2);
    // Whatever is edited, the rows fit the lines and hide just what is folded, broken lines too
    std::mt19937 rng(11);
    for (int round = 0; round < 60; round++) {
        static const char* const some[] = {"a {", "}", "bb(", ") c", "word word word word word word", "", "// x"};
        std::string text;
        for (int i = rng() % 40; i >= 0; i--) text += std::string(rng() % 4 * 2, ' ') + some[rng() % 7] + "\n";
        auto x = Document::fromText("/a.cpp", text);
        Editor f(x);
        const int columns = round % 2 ? 16 : 0;
        f.wrap.set(*x, columns, 4);
        for (int k = 0; k < 60; k++) {
            int l = rng() % x->lineCount();
            switch (rng() % 9) {
                case 0: f.foldLine(l, true, rng() % 2); break;
                case 1: f.foldLine(l, false, rng() % 2); break;
                case 2: f.setCursor({l, 0}); f.openFolds(); f.moveLines(rng() % 2 ? 1 : -1); break;
                case 3: { int z = std::min(l + (int)(rng() % 3), x->lineCount() - 1); x->apply({{{{l, 0}, {z, (int)x->line(z).size()}}, rng() % 2 ? "q" : "q {\n r\n}"}}); break; }
                case 4: f.undo(); break;
                case 5: f.fold((Editor::Folding)(rng() % 9)); break;
                case 6: f.setCursor({l, 0}); f.openFolds(); f.newline(); break;
                case 7: f.move((Editor::Unit)(rng() % 7), rng() % 2 ? 1 : -1, rng() % 2); break;
                default: f.wrap.set(*x, columns, 4);
            }
            std::vector<char> gone(x->lineCount());
            bool good = true;
            for (auto& r : f.folds()) { good &= r.from >= 0 && r.to > r.from && r.to < x->lineCount(); if (good) for (int i = r.from + 1; i <= r.to; i++) gone[i] = 1; }
            CHECK(good);
            int at = 0;
            for (int i = 0; i < x->lineCount(); i++) {
                int want = gone[i] ? 0 : columns ? (int)Wrap::split(x->line(i), columns, 4).size() : 1;
                if (f.wrap.count(i) != want || f.wrap.top(i) != at) { CHECK(false); break; }
                for (int r = 0; r < want; r++) CHECK(f.wrap.at(at + r, x->lineCount()) == std::pair(i, r));
                at += want;
            }
        }
    }
}
static void testReplaceInFiles(const std::string& dir) {
    sys::makeFolders(dir);
    auto run = [&](std::map<std::string, std::string> files, const std::string& q, FindOptions o, const std::string& with, std::function<void(std::vector<SearchHit>&)> between = {}) {
        std::vector<std::string> names;
        for (auto& [n, t] : files) { writeTextFile(dir + "/" + n, t); names.push_back(n); }
        std::vector<SearchHit> hits;
        std::vector<FileReplaced> out;
        bool done = false;
        searchFiles(dir, names, q, o, [&](auto h, bool fin) { hits.insert(hits.end(), h.begin(), h.end()); done = fin; });
        pump([&] { return done; }, 9000);
        std::sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return std::tie(a.path, a.line, a.start) < std::tie(b.path, b.line, b.start); });
        if (between) between(hits);
        std::map<std::string, std::vector<SearchHit>> by;
        for (auto& h : hits) by[h.path].push_back(h);
        done = false;
        replaceInFiles(dir, by, q, o, with, [&](auto r) { out = r; done = true; });
        pump([&] { return done; }, 9000);
        return out;
    };
    // Every other byte stays: the mark at the start, mixed line ends, bytes that are no text, a missing last line end
    std::string text = "\xEF\xBB\xBF" "cat\r\nCat cat\n\xff\xfe cat\r\n\r\nconcat";
    auto r = run({{"a.txt", text}, {"b.txt", "nothing"}}, "cat", {true, true, false}, "$1 dog");
    CHECK(r.size() == 1 && r[0].count == 3 && r[0].skipped == 0 && r[0].before == text);
    CHECK(readTextFile(dir + "/a.txt") == "\xEF\xBB\xBF" "$1 dog\r\nCat $1 dog\n\xff\xfe $1 dog\r\n\r\nconcat" && r[0].after == readTextFile(dir + "/a.txt"));
    r = run({{"a.txt", "k1=v1, k2=v2\nk3=v3"}}, "(\\w+)=(\\w+)", {false, false, true}, "$2\\n$1");
    CHECK(readTextFile(dir + "/a.txt") == "v1\nk1, v2\nk2\nv3\nk3");
    r = run({{"a.txt", "aaaa a"}}, "aa", {}, "a");
    CHECK(r[0].count == 2 && readTextFile(dir + "/a.txt") == "aa a");
    // Only the chosen ones, and none that changed since
    r = run({{"a.txt", "x x x\nx"}}, "x", {}, "y", [](auto& h) { h.erase(h.begin() + 1); });
    CHECK(r[0].count == 3 && readTextFile(dir + "/a.txt") == "y x y\ny");
    r = run({{"a.txt", "x one\nx two\nx"}}, "x", {}, "y", [&](auto&) { writeTextFile(dir + "/a.txt", "x one\nx 2\nx"); });
    CHECK(r[0].count == 2 && r[0].skipped == 1 && readTextFile(dir + "/a.txt") == "y one\nx 2\ny");
    r = run({{"a.txt", "x"}}, "x", {}, "y", [&](auto&) { sys::removeFile(dir + "/a.txt"); });
    CHECK(r[0].count == 0 && !r[0].error.empty() && !fileExists(dir + "/a.txt"));
    // Far into a long line, where only a part of it is kept with the hit
    r = run({{"a.txt", std::string(500, '-') + "x" + std::string(500, '+') + "x"}}, "x", {}, "yy");
    CHECK(r[0].count == 2 && readTextFile(dir + "/a.txt") == std::string(500, '-') + "yy" + std::string(500, '+') + "yy");
    // Text that is not saved takes the place of the file
    std::vector<SearchHit> hits;
    bool done = false;
    writeTextFile(dir + "/a.txt", "x");
    searchFiles(dir, {"a.txt"}, "x", {}, [&](auto h, bool fin) { hits.insert(hits.end(), h.begin(), h.end()); done = fin; }, 5000, {{"a.txt", "a\nx x"}});
    pump([&] { return done; }, 9000);
    CHECK(hits.size() == 2 && hits[0].line == 1);
}
static void testUnsaved(const std::string& tmp) {
    const std::string state = tmp + "/crash", all = state + "/unsaved";
    auto folders = [&] { int n = 0; for (auto& e : sys::entries(all)) n += e.kind == sys::Entry::Folder; return n; };
    Unsaved::Item a, b;
    a.path = "/x/a.txt"; a.text = "one\r\n\xff two"; a.modified = 1234567890123456789LL; a.size = 7; a.at = {1, 2};
    b.untitled = "untitled-4"; b.lang = "python"; b.text = "first"; b.front = true;
    {
        Unsaved u(state);
        CHECK(u.take().items.empty());
        u.put(1, a);
        u.put(2, b);
        b.text = "second";
        u.put(2, b);
        u.put(3, a);
        u.drop(3);
        u.session("{\"root\": \"/x\"}");
        u.flush();
        // A window that is still there keeps its own
        Unsaved other(state);
        auto l = other.take();
        CHECK(l.items.empty() && !l.session.isObject());
        other.finish();
        CHECK(folders() == 1);
    }  // gone without finish()
    {
        Unsaved u(state);
        auto l = u.take();
        CHECK(l.items.size() == 2 && l.session["root"].str() == "/x");
        if (l.items.size() == 2) {
            auto &x = l.items[0], &y = l.items[1];
            CHECK(x.path == a.path && x.text == a.text && x.modified == a.modified && x.size == 7 && x.at == Pos(1, 2) && !x.front);
            CHECK(y.untitled == "untitled-4" && y.text == "second" && y.lang == "python" && y.front);
        }
        u.put(1, a);
        u.flush();
    }  // again, before it was safe here: nothing is lost, and nothing is there twice
    {
        Unsaved u(state);
        CHECK(u.take().items.size() == 2);
        u.taken();
        CHECK(folders() == 1);
        u.finish();
        CHECK(folders() == 0);
    }
    { Unsaved u(state); u.put(1, a); }
    std::string bad;
    for (int i = 0; i < 3; i++) { Unsaved u(state); auto l = u.take(); CHECK(l.items.size() == 1 && l.given_up.empty()); }
    { Unsaved u(state); auto l = u.take(); CHECK(l.items.empty()); bad = l.given_up; CHECK(fileExists(bad + "/1.text")); u.finish(); }
    { Unsaved u(state); auto l = u.take(); CHECK(l.items.empty() && l.given_up.empty()); u.finish(); }
    CHECK(fileExists(bad + "/1.text"));

    // Restoring is an edit that can be undone
    std::string file = tmp + "/restore.txt", err;
    writeTextFile(file, "a\r\nb\r\nc\r\n");
    auto d = Document::open(file, err);
    auto [when, size] = d->stamped();
    CHECK(d->restore("a\r\nB\r\nc\r\nd", when, size, err) && d->dirty() && !d->changedOnDisk() && d->text() == "a\nB\nc\nd" && d->bytes() == "a\r\nB\r\nc\r\nd");
    std::vector<Cursor> none;
    d->undo(none);
    CHECK(!d->dirty() && d->text() == "a\nb\nc\n");
    CHECK(d->restore(d->bytes(), when, size, err) && !d->dirty());
    writeTextFile(file, "other");
    d = Document::open(file, err);
    CHECK(d->restore("mine", when, size, err) && d->dirty() && d->changedOnDisk());
}
static void testPlugins(const std::string& tmp) {
    const std::string dir = tmp + "/plug", state = tmp + "/plugstate";
    sys::makeFolders(dir + "/root/sub/deep");
    sys::makeFolders(state);
    std::string error;
    PluginInfo info;
    CHECK(!PluginInfo::parse(Json::parse(R"({"name": "a/b", "api": 1})"), info, error) && !PluginInfo::parse(Json::parse(R"({"name": "a", "api": 99})"), info, error));
    CHECK(!PluginInfo::parse(Json::parse(R"({"name": "a", "api": 1, "commands": [{"id": "workbench.action.quit"}]})"), info, error) && !PluginInfo::parse(Json::parse(R"({"name": "a", "api": 1, "settings": {"terminal.shell": "x"}})"), info, error));
    CHECK(PluginInfo::parse(Json::parse(R"({"name": "test", "api": 1, "start": ["file"], "commands": [{"id": "test.edit", "title": "E"}, {"id": "test.look", "title": "L"}], "settings": {"test.size": 5}, "permissions": {"edit": true, "files": "read", "names": ["named"]}})"), info, error) && error.empty());
    PluginHost::Window w;
    w.edit = [](Document& d, const std::vector<Edit>& e) { d.apply(e); };
    auto host = std::make_unique<PluginHost>(w, state);
    info.code = "/none";  // as one from others, with all of the limits
    host->add(info, testPlugin);
    writeTextFile(dir + "/root/in.txt", "inside");
    writeTextFile(dir + "/out.txt", "outside");
    writeTextFile(dir + "/named", "by name");
    std::error_code ignored;
    std::filesystem::create_symlink(sys::native(dir + "/out.txt"), sys::native(dir + "/root/link.txt"), ignored);
    host->folder(dir + "/root");
    host->configure({}, {{"test.size", Json(7)}});
    auto idle = [&] { CHECK(pump([&] { return host->idle(); }, 5000)); pump([] { return false; }, 5); };

    // The copy of the text, the changes told and the colours must agree with the document after any edits
    std::mt19937 rng(11);
    const char* bits[] = {"/*", "*/", "\"", "\n", "a", "b(", ")", "\n\n", "R\"x(", ")x\"", "\xc3\xa9", "// ", "'''", "\"\"\"", "x\ny\nz", ""};
    for (const char* lang : {"cpp", "python"}) for (int round = 0; round < 40; round++) {
        auto d = std::make_shared<Document>();
        d->setText("int main() {\n  /* x */ return 0;\n}\n// TODO\nlast");
        d->lang = langById(lang);
        d->listeners.push_back([&](const Change& c) { host->changed(*d, c); });
        host->opened(d);
        for (int k = 0; k < 60; k++) {
            auto rnd = [&] { int l = rng() % d->lineCount(); auto& s = d->line(l); size_t c = s.empty() ? 0 : rng() % (s.size() + 1); while (c && c < s.size() && ((unsigned char)s[c] & 0xC0) == 0x80) c--; return Pos{l, (int)c}; };
            Pos a = rnd(), b = rng() % 3 ? a : rnd();
            if (b < a) std::swap(a, b);
            d->apply({{{a, b}, bits[rng() % 16]}});
            if (k % 20 == 0) std::this_thread::yield();
        }
        std::vector<Cursor> cs;
        for (int k = rng() % 30; k > 0; k--) d->undo(cs);
        host->saved(*d);
        idle();
        std::string expect;
        for (int i = 0; i < d->lineCount(); i++) for (auto& t : d->tokens(i)) if (t.kind != Tok::Text) expect += std::to_string(i) + ":" + std::to_string(t.start) + "+" + std::to_string(t.len) + "=" + std::to_string((int)t.kind) + " ";
        {
            std::lock_guard l(seenLock);
            CHECK(seenSame);
            CHECK(seenText == d->text());
            CHECK(seenTokens == expect);
        }
        host->closed(*d);
    }

    // Edits, permissions, storage, and marks that arrive late
    auto d = std::make_shared<Document>();
    d->setText("one\ntwo\nthree\nfour\nfive\nsix");
    d->path = dir + "/root/one.txt";
    d->listeners.push_back([&](const Change& c) { host->changed(*d, c); });
    host->opened(d);
    host->view(*d, 0, 6);
    host->front(d.get(), {{0, 0}, {0, 0}});
    host->command("test.edit");
    idle();
    CHECK(d->text() == "newone\nwo\nthree\nfour\nfive\nsix");
    host->command("test.look");
    d->apply({{{{0, 0}, {0, 0}}, "a\nb\n"}});  // before its marks are there
    CHECK(pump([&] { std::lock_guard l(seenLock); return seenLog.find("timer;") != std::string::npos; }, 5000));
    idle();
    auto show = [&] { std::string s; for (auto& m : host->marks(*d, 0, 100)) s += std::to_string(m.line) + ":" + std::to_string(m.from) + "-" + std::to_string(m.to) + "/" + std::to_string(m.kind) + " "; return s; };
    CHECK(show() == "4:1-3/1 5:0-0/4 6:2-4/2 7:0-1/2 ");
    d->apply({Edit{{{4, 0}, {4, 0}}, "xy"}, Edit{{{5, 0}, {5, 0}}, "\n"}});
    CHECK(show() == "4:3-5/1 6:0-0/4 7:2-4/2 8:0-1/2 ");
    {
        std::lock_guard l(seenLock);
        std::string want = "setting=7;foreign=;read=inside;read=no;read=no;read=no;read=by name;stored=v\n\";timer;";
        CHECK(sys::kWindows || seenLog == want);
        if (!sys::kWindows && seenLog != want) printf("%s\n", seenLog.c_str());
    }
    host->configure({"test"}, {});
    idle();
    CHECK(host->marks(*d, 0, 100).empty() && !host->list()[0].running);
    host.reset();
    { std::lock_guard l(seenLock); CHECK(endsWith(seenLog, "stop;")); }
    CHECK(Json::parse(readTextFile(state + "/plugins/test.json"))[dir + "/root"]["k"].str() == "v\n\"");

    // .editorconfig: size, spaces, trimming, last line and line ends for a path
    CHECK(PluginInfo::parse(Json::parse(readTextFile(RES "/plugins/editorconfig/plugin.json")), info, error));
    host = std::make_unique<PluginHost>(w, state);
    host->add(info, nib_plugin_editorconfig);
    host->configure({}, {});
    writeTextFile(dir + "/.editorconfig", "[*]\nindent_size = 1\n");  // above the topmost one, so never read
    writeTextFile(dir + "/root/.editorconfig", "\xEF\xBB\xBF; note\nROOT = True\r\n[*]\nindent_style=space\nindent_size = 4 ; four\ntrim_trailing_whitespace = true\ninsert_final_newline = TRUE\n[*.{js,ts}]\nindent_size=2\n[Makefile]\nindent_style = tab\nindent_size = tab\ntab_width = 8\n[sub/**.x]\nindent_size = 3\n[sub/*.y]\nindent_size = 3\n[a{1..12}.z]\nindent_size = 5\n[[!ab]c.q]\nindent_size = 6\n[{one}.w]\nindent_size = 7\n[?.v]\nend_of_line = crlf\n");
    writeTextFile(dir + "/root/sub/.editorconfig", "[*.md]\ntrim_trailing_whitespace = false\nindent_size = unset\n[deep/*]\nindent_size = 9\n");
    std::vector<std::shared_ptr<Document>> open;
    auto look = [&](const std::string& file) {
        auto f = std::make_shared<Document>();
        f->path = dir + "/root/" + file;
        open.push_back(f);
        host->opened(f);
        idle();
        std::string s;
        for (int i = 0; i < NIB_OPT_COUNT; i++) s += std::to_string(host->option(*f, i)) + " ";
        return trim(s);
    };
    for (auto& [file, want] : std::vector<std::pair<std::string, std::string>>{{"a.c", "4 1 1 1 -1"}, {"a.ts", "2 1 1 1 -1"}, {"Makefile", "8 0 1 1 -1"}, {"sub/a.x", "3 1 1 1 -1"}, {"sub/deep/a.x", "9 1 1 1 -1"}, {"sub/a.y", "3 1 1 1 -1"}, {"a.y", "4 1 1 1 -1"},
            {"a12.z", "5 1 1 1 -1"}, {"a13.z", "4 1 1 1 -1"}, {"cc.q", "6 1 1 1 -1"}, {"ac.q", "4 1 1 1 -1"}, {"{one}.w", "7 1 1 1 -1"}, {"one.w", "4 1 1 1 -1"}, {"e.v", "4 1 1 1 1"}, {"sub/readme.md", "-1 1 0 1 -1"}}) {
        std::string got = look(file);
        CHECK(got == want);
        if (got != want) printf("%s: %s, not %s\n", file.c_str(), got.c_str(), want.c_str());
    }
}
// Plugins from others: what they can do, and that breaking a rule ends only them
static void testGuests(const std::string& tmp) {
    if (!*WASMTIME) return;
    const std::string dir = tmp + "/guest", state = tmp + "/gueststate", settings = tmp + "/guestsettings";
    for (auto& f : {dir + "/root", state, settings}) sys::makeFolders(f);
    writeTextFile(dir + "/root/in.txt", "inside");
    writeTextFile(dir + "/out.txt", "outside");
    std::string manifest = R"({"name": "guest", "title": "Guest", "api": 1, "code": "guest.wasm", "start": ["command"], "settings": {"guest.size": 5}, "permissions": {"files": "read", "edit": true, "commands": ["nib.allowed"]}, "commands": [)";
    const char* ids[] = {"read", "change", "hang", "outside", "crooked", "flood", "memory", "trap", "deep", "wild", "timers", "keep", "draw"};
    for (int i = 0; i < 13; i++) manifest += std::string(i ? ", " : "") + "{\"id\": \"guest." + ids[i] + "\", \"title\": \"x\"}";
    PluginInfo info;
    std::string error;
    CHECK(PluginInfo::parse(Json::parse(manifest + "]}"), info, error));
    CHECK(info.permissions() == (std::vector<std::string>{"files:read", "edit", "command:nib.allowed"}));
    CHECK(!PluginInfo::parse(Json::parse(R"({"name": "a", "api": 1, "code": "../a.wasm"})"), info, error) && !PluginInfo::parse(Json::parse(R"({"name": "a", "api": 1, "keybindings": [{"key": "cmd+s", "command": "workbench.action.quit"}]})"), info, error));
    PluginInfo::parse(Json::parse(R"({"name": "a", "title": "x\ny\u202ez", "api": 1})"), info, error);
    CHECK(info.title == "xyz");
    PluginInfo::parse(Json::parse(manifest + "]}"), info, error);
    info.code = GUESTS "/guest.wasm";

    std::vector<std::string> said, ran, opened, picks;
    std::function<void(int)> chosen;
    PluginHost::Window w;
    w.toast = [&](const std::string& t, bool) { said.push_back(t); };
    w.command = [&](const std::string& id) { ran.push_back(id); };
    w.open = [&](const std::string& p) { opened.push_back(p); };
    w.edit = [](Document& d, const std::vector<Edit>& e) { d.apply(e); };
    w.pick = [&](const std::string& t, const std::vector<PluginItem>& items, std::function<void(int)> f) { picks.push_back(t); for (auto& i : items) picks.push_back(i.label + "/" + i.detail); chosen = f; };
    Range selected;
    w.select = [&](Document&, Range r) { selected = r; };
    std::shared_ptr<Graph> graph;
    std::shared_ptr<Sides> sides;
    std::vector<PluginPart> parts;
    std::string drawn;
    int go = -1;
    w.graph = [&](std::shared_ptr<Page> p, const std::string& t, const std::string&, bool, int g) { graph = p->graph; drawn = t; go = g; };
    w.about = [&](const std::string&, int, std::vector<PluginPart> p) { parts = std::move(p); };
    w.sides = [&](Document&, std::shared_ptr<Sides> s) { sides = s; };
    PluginHost::Confined c{WASMTIME, settings, 400};
    std::unique_ptr<PluginHost> host;
    auto heard = [&](const std::string& what) { return pump([&] { return std::any_of(said.begin(), said.end(), [&](auto& s) { return s.find(what) != std::string::npos; }); }, 6000); };
    auto fresh = [&](const PluginInfo& i, const std::string& path) {
        host = std::make_unique<PluginHost>(w, state, c);
        host->add(i, nullptr);
        host->folder(dir + "/root");
        host->configure({}, {{"guest.size", Json(7)}});
        said.clear();
        auto d = std::make_shared<Document>();
        d->setText("int a;\n// two\nthree");
        d->lang = langById("cpp");
        d->path = path;
        d->listeners.push_back([&](const Change& x) { host->changed(*d, x); });
        host->opened(d);
        host->front(d.get(), {});
        return d;
    };
    auto idle = [&] { CHECK(pump([&] { return host->idle(); }, 5000)); pump([] { return false; }, 10); };

    auto d = fresh(info, dir + "/root/a.cpp");
    CHECK(!host->list()[0].running);
    host->command("guest.read");
    CHECK(heard("Guest: lines=3 front=1 revision=1 tokens=2 kind=12 needs=19 stored=4 in=6 out=-1 setting=7"));
    CHECK(heard("Guest: timer") && said[0] == "Guest: start");
    idle();
    CHECK(picks == (std::vector<std::string>{"Guest: Which", "one/1", "two/"}));
    if (chosen) chosen(1);
    CHECK(heard("pick=7 item=1"));
    CHECK(host->marks(*d, 0, 3).size() == 4);
    int before = d->revision;
    host->command("guest.change");
    CHECK(heard("change=0 new=1 was=1 revision=" + std::to_string(before + 1)));
    idle();
    CHECK(d->text() == "N\xef\xbf\xbd" "e!nt a;\n// two\nthree");
    CHECK(ran == (std::vector<std::string>{"nib.allowed", "guest.read"}) && opened.empty());
    CHECK(host->option(*d, NIB_OPT_TAB_SIZE) == 7 && selected == (Range{{1, 0}, {1, 2}}));
    host->command("guest.draw");
    CHECK(pump([&] { return graph && parts.size() == 1 && sides; }, 3000));
    if (graph && sides) {
        CHECK(drawn == "Guest: Tree" || drawn == "Tree");
        CHECK(graph->points.size() == 2 && graph->lines.size() == 1 && graph->names.size() == 1 && graph->names[0].text == "main" && go == 1);
        CHECK(parts[0].id == 5 && parts[0].text == "one");
        CHECK(sides->leftTitle == "Mine" && sides->rows.size() == 2 && sides->rows[0].block == 0 && sides->rows[1].block == -1 && sides->blocks[0].line == 0);
        graph->tell(NIB_GRAPH_NAME_DO, 3, "one");
        CHECK(heard("graph=" + std::to_string(NIB_GRAPH_NAME_DO) + " part=3 one"));
        sides->tell(NIB_SIDES_LEFT, 0);
        CHECK(heard("sides=" + std::to_string(NIB_SIDES_LEFT) + " part=0"));
    }
    said.clear();
    host->command("guest.memory");
    CHECK(heard("MB=2"));
    CHECK(said[0] == "Guest: MB=240 " || said[0] == "Guest: MB=224 ");
    host->configure({"guest"}, {});
    idle();
    CHECK(host->marks(*d, 0, 3).empty() && host->option(*d, NIB_OPT_TAB_SIZE) == -1);

    for (auto& [id, why] : std::vector<std::pair<std::string, std::string>>{{"hang", "did not answer"}, {"outside", "nib_text with a place outside"}, {"crooked", "nib_marks with a place outside"}, {"flood", "asks for more"}, {"trap", "gave up"},
            {"deep", "without end"}, {"wild", "out of bounds"}, {"timers", "too many timers"}, {"keep", "more than 8 MB"}}) {
        d = fresh(info, dir + "/root/a.cpp");
        host->command("guest." + id);
        bool right = heard("Guest was stopped: ") && heard(why);
        CHECK(right);
        if (!right) for (size_t i = 0; i < std::min<size_t>(said.size(), 4); i++) printf("%s: %s\n", id.c_str(), said[i].c_str());
        idle();
        CHECK(!host->list()[0].running && !host->list()[0].stopped.empty() && std::find(said.begin(), said.end(), "Guest: still here") == said.end());
        host->configure({"guest"}, {});
        host->configure({}, {});
        said.clear();
        host->command("guest.read");
        CHECK(heard("Guest: lines=3"));  // turned off and on, it is back
    }
    // Nib's own settings stay as they are, and without the permission so does everything
    d = fresh(info, settings + "/settings.json");
    writeTextFile(d->path, "x");
    host->command("guest.change");
    idle();
    CHECK(d->text() == "int a;\n// two\nthree" && host->option(*d, NIB_OPT_TAB_SIZE) == -1);
    auto less = info;
    less.edit = less.readFolder = false;
    less.runs.clear();
    ran.clear();
    d = fresh(less, dir + "/root/a.cpp");
    host->command("guest.change");
    host->command("guest.read");
    CHECK(heard("in=-1 out=-1"));
    idle();
    CHECK(d->text() == "int a;\n// two\nthree" && ran == std::vector<std::string>{"guest.read"});
    // Closing does not wait for one that hangs
    c.limitMs = 60000;
    d = fresh(info, dir + "/root/a.cpp");
    host->command("guest.hang");
    pump([] { return false; }, 300);
    auto t = std::chrono::steady_clock::now();
    host.reset();
    CHECK(msSince(t) < 3000);
    // Files that are no plugin
    auto bad = [&](const std::string& code, const std::string& why) {
        auto i = info;
        i.code = dir + "/bad.wasm";
        writeTextFile(i.code, code);
        d = fresh(i, dir + "/root/a.cpp");
        host->command("guest.read");
        bool right = heard(why);
        CHECK(right);
        if (!right) for (auto& s : said) printf("%s\n", s.c_str());
    };
    bad("hello", "Guest was stopped: ");
    bad(std::string("\0asm\1\0\0\0", 8), "no memory");
    bad(std::string("\0asm\1\0\0\0\1\4\1\x60\0\0\2\x0b\1\3env\3run\0\0", 27), "env::run");  // wants something Nib does not have
    c.library = dir + "/none";
    bad("hello", "Wasmtime could not be loaded: it is not there");
}
static void testProject(const std::string& dir) {
    writeTextFile(dir + "/a.py", "import os\n"); writeTextFile(dir + "/b.py", "x = 1\nimport sys\n"); makeDir((dir + "/skip")); writeTextFile(dir + "/skip/c.py", "import re\n");
    std::vector<std::string> files; bool done = false; std::vector<SearchHit> hits;
    indexFiles(dir, {"sk?p", "*.nothing"}, [&](auto f) { files = f; done = true; });
    CHECK(pump([&] { return done; }, 5000) && files.size() == 3);
    done = false;
    searchFiles(dir, files, "import", {}, [&](auto h, bool fin) { hits.insert(hits.end(), h.begin(), h.end()); done = fin; });
    CHECK(pump([&] { return done; }, 5000) && hits.size() == 2);
}
static std::string runGit(const std::string& dir, std::vector<std::string> args, bool raw = false) {
    std::string out; bool done = false;
    if (raw) args.insert(args.begin(), {"git", "-c", "user.name=Ada", "-c", "user.email=ada@example.com"});
    runAsync(raw ? args : gitArgs(args), dir, "", [&](int, std::string o) { out = o; done = true; });
    CHECK(pump([&] { return done; }, 20000));
    return out;
}
static void testGit(const std::string& tmp) {
    // Reverting every block of a random edit gives the committed text back, and the rows describe both sides.
    srand(7);
    for (int round = 0; round < 3000; round++) {
        auto text = [](int n) { std::string s; for (int i = 0; i < n; i++) s += std::string(i ? "\n" : "") + (char)('a' + rand() % 5); return s; };
        std::string was = text(rand() % 9 + 1), is = text(rand() % 9 + 1);
        Compared c{split(was, '\n'), split(is, '\n'), {}};
        Document d; d.setText(is);
        DiffView v;
        addChanges(v, "x", c.base, c.now);
        for (auto& r : v.rows) {
            if (r.oldNo) EQ(r.text, c.base[r.oldNo - 1]);
            if (r.newNo) EQ(r.text, d.line(r.newNo - 1));
        }
        for (int k = 0; k < 40; k++) {
            auto marks = diffMarks(c.base, c.now, &c.from);
            int at = -1;
            for (int i = 0; i < d.lineCount(); i++) if (marks[i]) at = i;
            if (at < 0) break;
            auto b = changeAt(c, at);
            CHECK(b.any());
            d.apply({revertEdit(c, b)});
            c.now = split(d.text(), '\n');
        }
        EQ(d.text(), was);
    }
    long long now = 1800000000;
    EQ(timeAgo(now + 5, now), "just now"); EQ(timeAgo(now - 60, now), "1 minute ago"); EQ(timeAgo(now - 86400 * 21, now), "3 weeks ago"); EQ(timeAgo(now - 86400 * 364, now), "12 months ago"); EQ(timeAgo(now - 86400 * 800, now), "2 years ago");

    std::string repo = tmp + "/repo";
    const std::string odd1 = sys::kWindows ? "\xC3\xBC'q.txt" : "\xC3\xBC\"q.txt";  // Windows allows neither " nor * in names
    makeDir(repo); makeDir((repo + "/sub"));
    runGit(repo, {"init", "-q", "-b", "main"}, true);
    std::string body; for (int i = 1; i <= 40; i++) body += "line " + std::to_string(i) + "\n";
    writeTextFile(repo + "/sub/a b.txt", body); writeTextFile(repo + "/gone.txt", "bye\n");
    runGit(repo, {"add", "-A"}, true); runGit(repo, {"commit", "-qm", "First\n\nWith a body"}, true);
    std::string e; CHECK(sys::move(repo + "/sub/a b.txt", repo + "/sub/" + odd1, e)); sys::removeFile(repo + "/gone.txt");
    size_t p = body.find("line 20\n"); body.replace(p, 7, "line XX"); body += "-- tail\n";
    writeTextFile(repo + "/sub/" + odd1, body);
    runGit(repo, {"add", "-A"}, true); runGit(repo, {"commit", "-qm", "Second"}, true);
    const std::string name = "sub/" + odd1;
    auto b = parseBlame(runGit(repo + "/sub", {"blame", "--porcelain", "--no-textconv", "HEAD", "--", odd1}));
    CHECK(b.commits.size() == 2 && b.line.size() == 41);
    if (b.line.size() == 41) {
        EQ(b.commits[b.line[0]].subject, "First"); EQ(b.commits[b.line[19]].subject, "Second"); EQ(b.commits[b.line[40]].subject, "Second");
        EQ(b.commits[b.line[0]].author, "Ada"); EQ(b.commits[b.line[0]].mail, "ada@example.com"); CHECK(b.orig[20] == 21 && b.commits[0].time > 1700000000);
    }
    auto log = parseLog(runGit(repo + "/sub", {"log", "--follow", "--name-status", kGitLogFormat, "--", odd1}), name);
    CHECK(log.size() == 2);
    if (log.size() == 2) { EQ(log[0].subject, "Second"); EQ(log[1].path, "sub/a b.txt"); }
    DiffView v;
    addCommit(v, runGit(repo, {"show", "--no-ext-diff", "--no-textconv", "-M", "--src-prefix=a/", "--dst-prefix=b/", kGitShowFormat, "HEAD"}), now);
    Page page;
    for (auto& r : v.rows) page.rows.push_back(r);
    std::string text = finishPage(page);
    EQ(v.rows[0].text, "Second");
    CHECK(text.find("gone.txt  deleted  +0 \u22121\nbye") != std::string::npos);
    CHECK(text.find("sub/a b.txt \u2192 " + name + "  +2 \u22121") != std::string::npos);
    CHECK(text.find("-- tail") != std::string::npos);
    int at = v.rowFor(name, 20);
    EQ(v.rows[at].text, "line XX"); CHECK(v.rows[at].kind == '+' && page.rows[at].from == 5 && page.rows[at].to == 7 && v.rows[at].newNo == 20);
    EQ(v.rows[v.rowFor(name, 41)].text, "-- tail");
    for (auto& r : v.rows) if (r.path == name && r.newNo) EQ(r.text, split(body, '\n')[r.newNo - 1]);

    // Staging, unstaging and the two sides of a file that has both
    auto write = [&](std::vector<std::string> args, const std::string& in, bool literal = true) {
        std::string o; int code = -9; bool end = false;
        runAsync(gitWriteArgs(args, literal), repo, in, [&](int st, std::string s) { code = st; o = s; end = true; }, 20000, true);
        CHECK(pump([&] { return end; }, 20000));
        return std::pair<int, std::string>(code, o);
    };
    auto changes = [&] { return parseChanges(runGit(repo, {"status", "--porcelain=v1", "-b", "-z", "-uall"})); };
    auto say = [](const std::vector<GitFile>& v) { std::string s; for (auto& g : v) s += std::string(s.empty() ? "" : ", ") + g.state + " " + (g.from.empty() ? "" : g.from + " > ") + g.path; return s; };
    std::string star = sys::kWindows ? "[o]ther.txt" : "*.txt";
    writeTextFile(repo + "/" + star, "star\n"); writeTextFile(repo + "/other.txt", "o\n"); writeTextFile(repo + "/" + name, body + "one\n");
    EQ(changes().branch, "main"); EQ(say(changes().open), "M " + name + ", ? " + star + ", ? other.txt");
    CHECK(write({"add", "-A", "--pathspec-from-file=-", "--pathspec-file-nul"}, star + '\0' + name + '\0').first == 0);
    writeTextFile(repo + "/" + name, body + "one\ntwo\n");
    EQ(say(changes().staged), "A " + star + ", M " + name); EQ(say(changes().open), "M " + name + ", ? other.txt");  // the star is a name, not a pattern
    CHECK(write({"reset", "-q", "--pathspec-from-file=-", "--pathspec-file-nul"}, star + '\0').first == 0);
    EQ(say(changes().staged), "M " + name);
    CHECK(write({"-c", "user.name=Ada", "-c", "user.email=a@x", "commit", "-F", "-"}, "Third \"quoted\" # kept\n", false).first == 0);
    EQ(trim(runGit(repo, {"log", "-1", "--format=%s"})), "Third \"quoted\" # kept"); EQ(say(changes().open), "M " + name + ", ? " + star + ", ? other.txt");
    auto none = write({"-c", "user.name=Ada", "-c", "user.email=a@x", "commit", "-F", "-"}, "x\n", false);
    CHECK(none.first != 0 && !none.second.empty());
    auto odd = parseChanges(std::string("## main...origin/main [ahead 2, behind 13]\0R  new\0old\0RM b\0a\0UU c\0 D d\0!! e\0", 73));
    CHECK(odd.ahead == 2 && odd.behind == 13); EQ(odd.upstream, "origin/main"); EQ(say(odd.staged), "R old > new, R a > b"); EQ(say(odd.open), "M b, U c, D d");
    EQ(parseChanges(std::string("## No commits yet on dev\0", 25)).branch, "dev"); EQ(parseChanges(std::string("## HEAD (no branch)\0", 20)).branch, "");
    runGit(repo, {"checkout", "-q", "--", "."}, true); sys::removeFile(repo + "/" + star); sys::removeFile(repo + "/other.txt");
    body += "one\n";

    // A repository must not be able to start programs through its own settings.
    std::string trap = repo + "/escaped", hit = "touch '" + trap + "'; cat";
    for (auto* k : {"core.fsmonitor", "filter.a=b.clean", "filter.a=b.process", "diff.x.command", "diff.x.textconv", "diff.external", "gpg.program", "core.pager"}) runGit(repo, {"config", k, hit}, true);
    runGit(repo, {"config", "log.showSignature", "true"}, true);
    writeTextFile(repo + "/.gitattributes", "* filter=a=b diff=x\n"); writeTextFile(repo + "/" + name, body + "more\n"); writeTextFile(repo + "/new.txt", "n\n");
    auto shield = gitFilterOverrides(runGit(repo, kGitFilters));
    CHECK(shield.size() == 9);
    std::string out; bool done = false;
    runAsync(gitArgs({"status", "--porcelain=v1", "-z", "-uall", "--ignore-submodules=dirty"}, shield), repo, "", [&](int, std::string o) { out = o; done = true; });
    pump([&] { return done; }, 9000);
    auto st = parseStatus(out);
    CHECK(st.size() == 3);
    for (auto& g : st) CHECK(g.path == name ? g.state == 'M' : g.state == '?');
    done = false;
    runAsync(gitArgs({"diff", "--no-ext-diff", "--no-textconv", "HEAD"}, shield), repo, "", [&](int, std::string o) { out = o; done = true; });
    pump([&] { return done; }, 9000);
    CHECK(out.find("+more") != std::string::npos);
    runGit(repo, {"blame", "--porcelain", "--no-textconv", "HEAD", "--", name}); runGit(repo, {"log", kGitLogFormat}); runGit(repo, {"show", "--no-ext-diff", "--no-textconv", kGitShowFormat, "HEAD"});
    CHECK(!fileExists(trap));
    // The trap itself works, so the check above means something.
    runGit(repo, {"status"}, true);
    CHECK(fileExists(trap));
}
extern "C" { NIB_PLUGIN(vim); }
// Every row: a text with | for the caret, keys, and what is there afterwards. The window is played by an editor.
static Pos advanced(const std::string& s) { size_t n = s.rfind('\n'); return {(int)std::count(s.begin(), s.end(), '\n'), int(n == std::string::npos ? s.size() : s.size() - n - 1)}; }
static void testVim(const std::string& tmp) {
    const std::string dir = tmp + "/vim", state = tmp + "/vimstate";
    sys::makeFolders(dir);
    sys::makeFolders(state);
    PluginInfo info;
    std::string error;
    CHECK(PluginInfo::parse(Json::parse(readTextFile(RES "/plugins/vim/plugin.json")), info, error, true));
    info.code.clear();
    auto d = std::make_shared<Document>();
    std::unique_ptr<Editor> e;
    std::unique_ptr<PluginHost> host;
    std::string said, copied, ran, before;
    int asked = 0;
    std::function<void(std::string)> answer;
    PluginHost::Window w;
    w.edit = [&](Document&, const std::vector<Edit>& v) { e->applyEdits(v); };
    w.select = [&](Document& d, Range r) { d.breakUndo(); e->select(r); };
    w.keyAgain = [&] { host->key("", false, *d, e->main().anchor, e->main().head); };
    w.status = [&](const std::string&, const std::string& s) { said = s; };
    w.copy = [&](const std::string& s) { copied = s; };
    w.prompt = [&](const std::string&, const std::string& t, std::function<void(std::string)> f) { asked++; before = t; answer = f; };
    w.command = [&](const std::string& c) {
        if (c == "undo") e->undo(); else if (c == "redo") e->redo(); else if (c == "cursorDown") e->move(Editor::Line, 1, false); else if (c == "cursorUp") e->move(Editor::Line, -1, false);
        else if (c == "editor.action.insertLineAfter") e->insertLine(false); else if (c == "editor.action.insertLineBefore") e->insertLine(true);
        else if (c == "editor.action.indentLines") e->indentLines(1); else if (c == "editor.action.outdentLines") e->indentLines(-1); else if (c == "editor.action.commentLine") e->toggleComment();
        else ran += c + ";";
    };
    host = std::make_unique<PluginHost>(w, state);
    host->add(info, nib_plugin_vim);
    host->configure({}, {{"vim.enabled", Json(true)}, {"vim.ctrlKeys", Json(true)}, {"vim.yankToClipboard", Json(true)}, {"vim.highlightSearch", Json(true)}});
    host->folder(dir);
    auto settle = [&] { bool ok = pump([&] { return !host->keyBusy() && host->idle(); }, 5000); CHECK(ok); return ok; };
    // <name> is a key, everything else is typed. After : / and ? the rest up to <enter> is the answer.
    auto press = [&](const std::string& keys) {
        for (size_t i = 0; i < keys.size();) {
            if (!settle()) return;
            std::string k = keys.substr(i, 1);
            bool named = k == "<" && keys.find('>', i) != std::string::npos && i + 1 < keys.size() && islower((unsigned char)keys[i + 1]);
            if (named) { size_t z = keys.find('>', i); k = keys.substr(i + 1, z - i - 1); i = z + 1; } else i++;
            const int was = asked;
            if (named ? host->wantsKey(k) : host->wantsText()) host->key(k, !named, *d, e->main().anchor, e->main().head);
            else if (!named) e->type(k);
            else if (k == "enter") e->newline(); else if (k == "left") e->move(Editor::Char, -1, false);
            if (!settle()) return;
            if (asked != was) { size_t z = keys.find("<enter>", i); answer(before + keys.substr(i, z - i)); i = z + 7; }
        }
        settle();
    };
    auto check = [&](const std::string& from, const std::string& keys, const std::string& to) {
        e.reset();
        if (d->revision) host->closed(*d);
        d = std::make_shared<Document>();
        size_t at = from.find('|');
        std::string t = from;
        t.erase(at, 1);
        d->setText(t);
        d->lang = langById("cpp");
        d->path = dir + "/a.cpp";
        d->listeners.push_back([&](const Change& c) { host->changed(*d, c); });
        e = std::make_unique<Editor>(d);
        e->select({advanced(from.substr(0, at)), advanced(from.substr(0, at))});
        host->opened(d);
        host->view(*d, 0, d->lineCount());
        host->front(d.get(), {});
        settle();
        pump([] { return false; }, 3);
        press(keys);
        std::string now = d->text();
        size_t o = 0;
        for (int l = 0; l < e->main().head.line; l++) o = now.find('\n', o) + 1;
        now.insert(o + e->main().head.col, "|");
        checks++;
        if (now != to) { fails++; printf("vim: %s\n  in   %s\n  want %s\n  got  %s\n", keys.c_str(), Json(from).dump().c_str(), Json(to).dump().c_str(), Json(now).dump().c_str()); }
    };
    const std::vector<std::array<const char*, 3>> all = {
#include "vim_cases.h"
    };
    for (auto& [from, keys, to] : all) check(from, keys, to);
    check("a|b", "", "a|b"); CHECK(said == "NORMAL");
    check("a|b", "v", "ab|"); CHECK(said == "VISUAL");
    check("a|b", "i", "a|b"); CHECK(said == "INSERT");
    check("a|b", "2d", "a|b"); CHECK(said == "NORMAL  2d");
    check("|one two", "yw", "|one two"); CHECK(copied == "one ");
    ran.clear();
    check("|a", "gdzz:w<enter>zR", "|a"); CHECK(ran.find("editor.action.revealDefinition;nib.caretToCentre;workbench.action.files.save;editor.unfoldAll;") != std::string::npos);
    host->configure({}, {{"vim.enabled", Json(false)}});
    CHECK(settle() && pump([&] { return !host->hasKeys(); }, 1000) && !host->wantsText() && !host->hasKeys());
}
static void testRegexThreads() {  // several files are searched at once
    std::atomic<int> wrong{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < 8; t++) pool.emplace_back([&] {
        for (int k = 0; k < 400; k++) {
            Finder f("N[e]+dle ([0-9]+)$", {true, false, true});
            size_t a, b;
            for (int i = 0; i < 40; i++) wrong += !f.next("Needle " + std::to_string(i), 0, a, b) + f.next(std::string(100, ' ') + "needles", 0, a, b);
        }
    });
    for (auto& t : pool) t.join();
    SAME(wrong.load(), 0);
}
static void testDevbox(const std::string& dir) {
    std::string err;
    const std::string p = dir + "/My Project";
    std::filesystem::create_directories(sys::native(p + "/.devcontainer/other"));
    devbox::Config c;
    const std::string file = p + "/.devcontainer/devcontainer.json";
    auto read = [&](const std::string& text) { CHECK(sys::saveFile(file, text, err)); err.clear(); return devbox::read(file, p, c, err); };
    auto has = [](const devbox::Argv& a, const devbox::Argv& part) { return std::search(a.begin(), a.end(), part.begin(), part.end()) != a.end(); };
    CHECK(devbox::find(p).empty());
    CHECK(read("// what it is\n{\"image\": \"python:3\", \"forwardPorts\": [8000, \"9000\", \"db:5432\"], \"containerEnv\": {\"A\": \"${containerWorkspaceFolder}/x\", \"N\": 3, \"L\": \"${localEnv:NIB_NOT_THERE:else}\"},"
               " \"mounts\": [\"type=volume,target=/v\", {\"type\": \"bind\", \"source\": \"/a,b\", \"target\": \"/c\"}], \"runArgs\": [\"--gpus\", \"all\"], \"init\": true, \"features\": {\"ghcr.io/x/node:1\": {}},"
               " \"remoteEnv\": {\"PATH\": \"${containerEnv:PATH}:/more\", \"NONE\": null, \"D\": \"${containerEnv:NO:def}\"}, \"postCreateCommand\": \"echo a b\", \"postStartCommand\": [\"ls\", \"-l a\"],"
               " \"postAttachCommand\": {\"one\": \"x\", \"two\": [\"y\", \"z\"]}, \"remoteUser\": \"me\",}"));
    EQ(c.workspace, "/workspaces/My Project");
    CHECK(startsWith(c.name, "nib-my-project-") && c.title == "My Project" && remote::validHost(remote::ofContainer(c.name)) && c.idle);
    auto run = devbox::run(c);
    CHECK(has(run, {"--name", c.name}) && has(run, {"-p", "127.0.0.1:8000:8000", "-p", "127.0.0.1:9000:9000"}) && has(run, {"-e", "A=/workspaces/My Project/x", "-e", "N=3", "-e", "L=else"}) && has(run, {"--gpus", "all", "--init"}));
    CHECK(has(run, {"--mount", "type=bind,source=" + p + ",target=/workspaces/My Project"}) && has(run, {"--mount", "type=volume,target=/v", "--mount", "type=bind,\"source=/a,b\",target=/c"}) && has(run, {"--entrypoint", "/bin/sh", "python:3", "-c"}));
    CHECK(has(run, {"--label", "dev.nib.folder=" + p}) && c.ignored.size() == 2 && c.ignored[1] == "the feature node:1");
    auto v = devbox::toolVariables(c, Json::array({"PATH=/bin", "X=1"}));
    CHECK(v.size() == 2 && v[0] == "PATH=/bin:/more" && v[1] == "D=def");
    auto two = devbox::commands(c.postAttach);
    CHECK(two.size() == 2 && two[0] == (devbox::Argv{"/bin/sh", "-c", "x"}) && two[1] == (devbox::Argv{"y", "z"}));
    EQ(devbox::readable(devbox::commands(c.postCreate)[0]), "echo a b");
    EQ(devbox::readable(devbox::commands(c.postStart)[0]), "ls \"-l a\"");
    CHECK(devbox::commands(Json()).empty() && devbox::commands("  ").empty());
    CHECK(devbox::inside("n", "me", "/w", {"A=1"}, {"ls"}) == (devbox::Argv{"exec", "-u", "me", "-w", "/w", "-e", "A=1", "n", "ls"}));
    // What the image says about itself counts where the project says nothing
    devbox::fromImage(c, "[{\"remoteUser\": \"vscode\", \"containerUser\": \"root\"}, {\"remoteEnv\": {\"D\": \"no\", \"E\": \"yes\"}}]");
    CHECK(c.user == "me" && c.containerUser == "root" && devbox::toolVariables(c, Json()).back() == "E=yes" && devbox::toolVariables(c, Json()).size() == 3);
    const std::string name = c.name, mark = c.mark;
    CHECK(read("{\"image\": \"gcc\", \"workspaceMount\": \"source=${localWorkspaceFolder}/sub,target=/w,type=bind\", \"workspaceFolder\": \"/w/\", \"overrideCommand\": false}") && c.name == name && c.mark != mark && c.workspace == "/w" && !c.idle);
    CHECK(has(devbox::run(c), {"--mount", "source=" + p + "/sub,target=/w,type=bind", "-w", "/w"}) && devbox::run(c).back() == "gcc" && c.user.empty());
    // Dockerfiles
    CHECK(!read("{\"build\": {\"dockerfile\": \"Dockerfile\", \"context\": \"..\", \"target\": \"dev\", \"args\": {\"V\": \"3\"}}}") && err.find("Cannot read") != err.npos);
    CHECK(sys::saveFile(p + "/.devcontainer/Dockerfile", "FROM a\n", err) && devbox::read(file, p, c, err));
    CHECK(devbox::build(c) == (devbox::Argv{"build", "-t", c.name, "-f", p + "/.devcontainer/Dockerfile", "--target", "dev", "--build-arg", "V=3", p}) && devbox::builtImage(c) == c.name);
    const std::string before = c.mark;
    CHECK(sys::saveFile(p + "/.devcontainer/Dockerfile", "FROM b\n", err) && devbox::read(file, p, c, err) && c.mark != before);
    // Compose
    CHECK(sys::saveFile(p + "/compose.yml", "services: {}\n", err));
    CHECK(!read("{\"dockerComposeFile\": \"../compose.yml\"}") && err.find("\"service\"") != err.npos);
    CHECK(read("{\"dockerComposeFile\": [\"../compose.yml\"], \"service\": \"app\", \"runServices\": [\"db\", \"app\"], \"workspaceFolder\": \"/src\", \"forwardPorts\": [80], \"containerEnv\": {\"P\": \"a$b\"}, \"overrideCommand\": true, \"runArgs\": [\"-x\"]}"));
    CHECK(devbox::composeUp(c, "/x.yml", false) == (devbox::Argv{"compose", "-p", c.name, "-f", p + "/compose.yml", "-f", "/x.yml", "up", "-d", "app", "db"}) && c.ignored.size() == 1);
    Json s = Json::parse(devbox::composeExtra(c))["services"]["app"];
    CHECK(s["container_name"].str() == c.name && s["environment"].a[0].str() == "P=a$$b" && s["ports"].a[0].str() == "127.0.0.1:80:80" && s["entrypoint"].a.size() == 3 && s["labels"]["dev.nib.mark"].str() == c.mark);
    // What is wrong is said
    for (std::string t : {"[]", "{", "{}", "{\"image\": \"a\", \"workspaceMount\": \"x\"}", "{\"image\": \"a\", \"workspaceFolder\": \"w\"}"}) CHECK(!read(t) && !err.empty());
    CHECK(Json::parse(devbox::fresh("a \"b\"", "x:1"))["name"].str() == "a \"b\"" && read(devbox::fresh("a", "x:1")) && devbox::commands(c.postCreate).empty());
    CHECK(sys::saveFile(p + "/.devcontainer/other/devcontainer.json", "{\"image\": \"a\"}", err));
    auto all = devbox::find(p);
    CHECK(all.size() == 2 && all[0] == file && devbox::read(all[1], p, c, err) && c.name != name);
    for (std::string h : {"container=web", "container=a.b_c-1"}) CHECK(remote::validHost(h) && remote::container(h) == remote::shown(h));
    for (std::string h : {"container=", "container=-x", "container=a b", "container=a/b", "container=a;b"}) CHECK(!remote::validHost(h));
    CHECK(remote::container("me@box").empty() && remote::shown("me@box") == "me@box");
#ifndef _WIN32
    // Docker Desktop is only on the path of terminals. Apps that the Finder starts have to know where it is
    const std::string home = getenv("HOME") ? getenv("HOME") : "", bin = dir + "/.docker/bin";
    std::filesystem::create_directories(bin);
    CHECK(sys::saveFile(bin + "/nib-docker", "#!/bin/sh\n", err));
    std::filesystem::permissions(bin + "/nib-docker", std::filesystem::perms::owner_all);
    setenv("HOME", dir.c_str(), 1);
    EQ(findProgram("nib-docker"), bin + "/nib-docker");
    setenv("HOME", home.c_str(), 1);
#endif
}
#ifdef HELPERS
static void testRemotePaths() {
    for (std::string p : {"nib-ssh://me@box:22/a b/\xc3\xbc#?.c", "nib-ssh://box/C:/x/y.py"}) EQ(uriToPath(pathToUri(p)), p);
    EQ(pathToUri("nib-ssh://box/a b"), "nib-ssh://box/a%20b");
    {
        Json j = Json::parse(R"({"uri": "file:///a", "text": "file:///b", "changes": {"file:///c": [{"newText": "file:///d"}]}, "n": ["file:///e", "file://"]})"), was = j;
        changeUris(j, "file://", "nib-ssh://box");
        EQ(j.dump(), Json::parse(R"({"uri": "nib-ssh://box/a", "text": "file:///b", "changes": {"nib-ssh://box/c": [{"newText": "file:///d"}]}, "n": ["nib-ssh://box/e", "file://"]})").dump());
        changeUris(j, "nib-ssh://box", "file://");
        EQ(j.dump(), was.dump());
    }
    const std::string h = "nib-ssh://me@box:22";
    CHECK(remote::is(h) && remote::is(h + "/a") && !remote::is("nib-ssh://") && !remote::is("/a"));
    EQ(remote::host(h + "/a/b"), "me@box:22"); EQ(remote::host("/a"), "");
    EQ(remote::inner(h + "/a/b"), "/a/b"); EQ(remote::inner(h), "/"); EQ(remote::inner(h + "/"), "/"); EQ(remote::inner(h + "//a//b/"), "/a/b"); EQ(remote::inner("/a"), "/a");
    EQ(remote::inner(h + "/C:/a"), "C:/a"); EQ(remote::inner(h + "/C:"), "C:/"); EQ(remote::inner(h + "/c:x"), "/c:x");
    EQ(remote::outer("box", "/a/b"), "nib-ssh://box/a/b"); EQ(remote::outer("box", "/"), "nib-ssh://box"); EQ(remote::outer("box", "C:/a"), "nib-ssh://box/C:/a"); EQ(remote::outer("box", "C:/"), "nib-ssh://box/C:");
    CHECK(sys::isAbsolute(h + "/a") && sys::isRoot(h) && sys::isRoot(h + "/C:") && !sys::isRoot(h + "/a"));
    EQ(dirName(h + "/a/b"), h + "/a"); EQ(dirName(h + "/a"), h); EQ(dirName(h), h);
    for (auto* good : {"box", "me@box.example.org", "me@box:2222", "10.0.0.1", "me@[::1]:22", "WORK\\me@box"}) CHECK(remote::validHost(good));
    for (auto* bad : {"", "-oProxyCommand=x", "me@-x", "a b", "a;b", "a/b", "a$b", "a\nb"}) CHECK(!remote::validHost(bad));
    std::string raw("a\0b", 3), all = packFrame(Json::object({{"op", "x"}}), raw) + packFrame(Json::object({{"n", 2}}));
    FrameReader r;
    std::vector<Frame> got;
    for (char c : all) CHECK(r.feed(&c, 1, got));
    CHECK(got.size() == 2 && got[0].head["op"].str() == "x" && got[0].data == raw && got[1].head["n"].integer() == 2 && got[1].data.empty());
    CHECK(!FrameReader().feed("\xff\xff\xff\xff\xff\xff\xff\xff", 8, got));
}
// The real ssh and the real server for it, which ssh starts itself, so nothing listens on the network. Its home is a folder of
// the test. On macOS only root may begin a session, so there it ends once the key was accepted.
static void testRealSsh(const std::string& dir) {
    const std::string server = findProgram("/usr/sbin/sshd"), home = dir + "/ssh home", keys = dir + "/keys";
    if (sys::kWindows || server.empty() || findProgram("ssh-keygen").empty()) { printf("skipped: no server for ssh here\n"); return; }
    std::string err, text, why;
    CHECK(sys::makeFolder(home, err) && sys::makeFolder(keys, err) && sys::saveFile(home + "/a.txt", "far\n", err));
    int made = 0;
    for (std::string k : {"server", "plain", "locked"})
        runAsync({"ssh-keygen", "-q", "-t", "ed25519", "-N", k == "locked" ? "open sesame" : "", "-f", keys + "/" + k}, "", "", [&](int status, std::string) { CHECK(status == 0); made++; });
    CHECK(pump([&] { return made == 3; }, 20000));
    std::string plain, locked;
    CHECK(sys::readFile(keys + "/plain.pub", plain, err) && sys::readFile(keys + "/locked.pub", locked, err));
    CHECK(sys::saveFile(keys + "/allowed", plain + locked, err));
    CHECK(sys::saveFile(keys + "/enter", "#!/bin/sh\nHOME='" + home + "' exec /bin/sh -c \"$SSH_ORIGINAL_COMMAND\"\n", err));
    CHECK(sys::saveFile(keys + "/config", "HostKey \"" + keys + "/server\"\nAuthorizedKeysFile \"" + keys + "/allowed\"\nStrictModes no\nPasswordAuthentication no\nKbdInteractiveAuthentication no\nUsePAM no\nPidFile none\nForceCommand /bin/sh '" + keys + "/enter'\n", err));
    int confirms = 0, secrets = 0;
    std::string secret = "open sesame";
    bool session = true;
    auto connect = [&](const std::string& key, bool quiet) {
        remote::Options o;
        sys::removeFile(keys + "/log");
        o.arguments = {"-F", "none", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none", "-i", keys + "/" + key, "-o", "UserKnownHostsFile=\"" + keys + "/known\"", "-o", "GlobalKnownHostsFile=none",
                       "-o", "ProxyCommand=" + server + " -i -f '" + keys + "/config' -E '" + keys + "/log'"};
        o.helpers = HELPERS;
        o.ask = NIB_PROGRAM;
        o.quiet = quiet;
        o.question = [&](const remote::Question& q, auto answer) {
            if (q.kind == remote::Question::Install) return answer("yes");
            if (q.kind == remote::Question::Confirm) { confirms++; return answer("yes"); }
            secrets++;
            answer(secret);
        };
        bool done = false, ok = false;
        remote::connect("nib.test", o, [&](bool y, std::string w) { ok = y; why = w; done = true; });
        CHECK(pump([&] { return done; }, 40000));
        sys::readFile(keys + "/log", text, err);
        if (sys::kMac && !ok && text.find("Accepted publickey") != text.npos && text.find("Could not create new audit session") != text.npos) { session = false; return true; }
        return ok;
    };
    CHECK(!connect("plain", true) && remote::refused(why) && confirms == 0);  // the host is not known, and nobody is asked
    if (!connect("plain", false)) { printf("%s\n%s\n", why.c_str(), text.c_str()); CHECK(false); return; }
    CHECK(confirms == 1 && secrets == 0);
    if (session) CHECK(remote::about("nib.test").system == sys::kSystem && sys::readFile(remote::outer("nib.test", sys::realPath(home)) + "/a.txt", text, err) && text == "far\n" && isDir(home + "/.nib/helper"));
    remote::disconnect("nib.test");
    CHECK(connect("plain", true) && confirms == 1);
    remote::disconnect("nib.test");
    CHECK(!connect("locked", true) && remote::refused(why) && secrets == 0);
    CHECK(connect("locked", false) && secrets == 1);
    remote::disconnect("nib.test");
    secret = "wrong";
    CHECK(!connect("locked", false) && remote::refused(why));
}
static void testRemote(const std::string& dir) {
    testRemotePaths();
    for (auto [typed, path] : std::vector<std::pair<std::string, std::string>>{
             {"box", "nib-ssh://box/?"}, {"me@box:2222", "nib-ssh://me@box:2222/?"}, {"box:", "nib-ssh://box/~"}, {"box:~", "nib-ssh://box/~"}, {"box:~/a b", "nib-ssh://box/~/a b"}, {"box:work/x", "nib-ssh://box/~/work/x"},
             {"box:/srv/www/", "nib-ssh://box/srv/www"}, {"box:/", "nib-ssh://box"}, {"box:2222:/srv", "nib-ssh://box:2222/srv"}, {"box:2222:x", "nib-ssh://box:2222/~/x"}, {"box:/a.cpp:12:3", "nib-ssh://box/a.cpp:12:3"},
             {"win:C:\\Users\\me", "nib-ssh://win/C:/Users/me"}, {"win:c:/x", "nib-ssh://win/c:/x"}, {"[::1]", "nib-ssh://[::1]/?"}, {"me@[::1]:2222:/x", "nib-ssh://me@[::1]:2222/x"}, {"ssh://me@box:22/srv", "nib-ssh://me@box:22/srv"}, {"ssh://box", "nib-ssh://box/?"},
             {"-oProxyCommand=x", ""}, {"a b:/x", ""}, {":/x", ""}, {"", ""}, {"[::1", ""}})
        EQ(remote::typedAddress(typed), path);
    std::string err, home = dir + "/far home", text;
    CHECK(sys::makeFolder(home, err) && sys::makeFolder(home + "/p", err) && sys::makeFolder(home + "/p/sub", err));
    CHECK(sys::saveFile(home + "/p/a.txt", "one\n", err) && sys::saveFile(home + "/p/sub/b.txt", "two", err));
    std::set<std::string> already;  // of a Nib that runs
    for (auto& e : sys::entries(dirName(dir))) already.insert(e.name);
    int asked = 0, lost = 0, changes = 0;
    std::optional<std::string> reply = "yes";
    std::string question, version = "OpenSSH_9.9p2";
    bool quiet = false;
    auto connect = [&](const std::string& host, std::string& why) {
        remote::Options o;
        o.quiet = quiet;
        o.program = "NIB_FAKE_HOME=" + home;
        o.arguments = {"NIB_FAKE_VERSION=" + version, findProgram(sys::kWindows ? "python" : "python3"), FAKE_SSH};
        o.helpers = HELPERS;
        o.ask = NIB_PROGRAM;
        o.question = [&](const remote::Question& q, auto answer) { asked++; if (q.kind != remote::Question::Install || reply) question = q.text; answer(q.kind == remote::Question::Install && reply ? "yes" : reply); };
        o.lost = [&] { lost++; };
        bool done = false, ok = false;
        remote::connect(host, o, [&](bool y, std::string w) { ok = y; why = w; done = true; });
        CHECK(pump([&] { return done; }, 40000));
        return ok;
    };
    std::string why;
    CHECK(!connect("gone", why) && why.find("Could not resolve hostname gone") != why.npos && remote::state("gone") == remote::State::Off);
    CHECK(!connect("-x", why) && !why.empty());
    reply.reset();
    CHECK(!connect("box", why) && why.empty() && asked == 1);  // the helper was not wanted
    CHECK(!fileExists(home + "/.nib"));
    CHECK(!sys::fileInfo("nib-ssh://box/") && !sys::readFile("nib-ssh://box/x", text, err) && err == "not connected to box");
    reply = "yes";
    if (!connect("box", why)) { printf("%s\n", why.c_str()); CHECK(false); return; }
    CHECK(asked == 2 && remote::state("box") == remote::State::On && remote::about("box").system == sys::kSystem);
    EQ(sys::realPath(remote::about("box").home), sys::realPath(home));

    // Files, through the functions everything uses
    remote::onChange([&] { changes++; });
    const std::string p = remote::outer("box", sys::realPath(home)) + "/p";
    CHECK(!remote::known(p) && isDir(p) && isDir(p + "/sub") && !isDir(p + "/a.txt") && fileExists(p + "/a.txt") && !fileExists(p + "/nothing") && !fileExists(p + "/no/thing"));
    auto l = listDir(p);
    CHECK(remote::known(p) && l.size() == 2 && l[0].name == "sub" && l[0].dir && l[1].name == "a.txt" && !l[1].dir);
    CHECK(sys::readFile(p + "/a.txt", text, err) && text == "one\n" && absolutePath(p + "/sub/../a.txt") == p + "/a.txt");
    auto before = sys::fileInfo(p + "/a.txt");
    std::string odd("\0\xff\r\n\"x", 6);
    odd += std::string(300000, 'z');
    CHECK(sys::saveFile(p + "/a.txt", odd, err));
    auto after = sys::fileInfo(p + "/a.txt");
    CHECK(before && after && after->size == (long long)odd.size() && after->modified != before->modified);
    CHECK(sys::readFile(p + "/a.txt", text, err) && text == odd && sys::readFile(home + "/p/a.txt", text, err) && text == odd);
    CHECK(sys::saveFile(p + "/new name \u00e4.txt", "x", err) && fileExists(p + "/new name \u00e4.txt") && fileExists(home + "/p/new name \u00e4.txt"));
    CHECK(sys::makeFolder(p + "/f", err) && !sys::makeFolder(p + "/f", err) && !err.empty() && isDir(p + "/f"));
    sys::makeFolders(p + "/f/g/h");
    CHECK(isDir(p + "/f/g/h") && sys::duplicate(p + "/a.txt", p + "/f/c.txt", err) && !sys::duplicate(p + "/a.txt", p + "/f/c.txt", err) && sys::move(p + "/f/c.txt", p + "/f/d.txt", err));
    CHECK(!fileExists(p + "/f/c.txt") && fileExists(p + "/f/d.txt") && sys::duplicate(p + "/f", p + "/f2", err) && isDir(p + "/f2/g/h"));
    CHECK(remote::erase(p + "/f", err) && !fileExists(p + "/f") && !fileExists(home + "/p/f") && fileExists(home + "/p/f2/d.txt"));
    // From here to there and back
    CHECK(sys::duplicate(home + "/p/f2", p + "/f3", err) && isDir(p + "/f3/g/h") && sys::duplicate(p + "/f3", home + "/back", err) && sys::readFile(home + "/back/d.txt", text, err) && text == odd);
    CHECK(!sys::move(p + "/a.txt", home + "/a.txt", err) && fileExists(p + "/a.txt"));
    // What somebody else does there
    changes = 0;
    CHECK(listDir(p + "/sub").size() == 1 && sys::here::saveFile(home + "/p/sub/other.txt", "from outside", err));
    CHECK(pump([&] { return listDir(p + "/sub").size() == 2; }, 5000) && pump([&] { return changes > 0; }, 1000) && sys::readFile(p + "/sub/other.txt", text, err) && text == "from outside");
    CHECK(sys::here::saveFile(home + "/p/sub/other.txt", "changed", err));
    CHECK(pump([&] { return sys::readFile(p + "/sub/other.txt", text, err) && text == "changed"; }, 5000));
    CHECK(sys::here::saveFile(home + "/p/sub/third.txt", "", err) && remote::look(p + "/sub", err) && fileExists(p + "/sub/third.txt"));
    bool warm = false;
    const std::string q = remote::outer("box", sys::realPath(home) + "/back");
    remote::warm({q, q + "/d.txt", q + "/none"}, [&] { warm = true; });
    CHECK(pump([&] { return warm; }, 5000) && remote::known(q) && remote::known(q + "/d.txt"));
    std::vector<std::string> files;
    bool done = false;
    indexFiles(p, {"f2", "f3"}, [&](auto f) { files = f; done = true; });
    CHECK(pump([&] { return done; }, 20000) && files.size() == 5 && files[0] == "a.txt" && files[2] == "sub/b.txt");

    // Searching happens over there, in the files of the last list, and finds the same as here
    auto look = [&](const std::string& root, const std::vector<std::string>& in, const std::string& q, FindOptions opt = {}, std::map<std::string, std::string> open = {}, int limit = 5000) {
        std::vector<SearchHit> hits;
        done = false;
        auto job = searchFiles(root, in, q, opt, [&](auto h, bool all) { hits.insert(hits.end(), h.begin(), h.end()); done = all; }, limit, std::move(open));
        CHECK(pump([&] { return done; }, 20000));
        std::sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return std::tie(a.path, a.line, a.start) < std::tie(b.path, b.line, b.start); });
        std::string r = job->error;
        for (auto& h : hits) r += h.path + ":" + std::to_string(h.line) + ":" + std::to_string(h.start) + "-" + std::to_string(h.end) + "+" + std::to_string(h.offset) + " " + h.text + "\n";
        return r;
    };
    auto list = [&](const std::vector<std::string>& exclude = {}) { done = false; indexFiles(p + "/many", exclude, [&](auto f) { files = f; done = true; }); CHECK(pump([&] { return done; }, 20000)); return files; };
    const std::string near = home + "/p/many";
    CHECK(sys::makeFolder(near, err) && sys::makeFolder(near + "/deep", err));
    for (int i = 0; i < 300; i++) CHECK(sys::here::saveFile(near + (i % 2 ? "/deep/f" : "/f") + std::to_string(i) + ".txt", "Needle " + std::to_string(i) + "\n" + std::string(100, ' ') + "needles\xff\n" + (i == 7 ? "needle\tn\xc3\xa4hen" : ""), err));
    CHECK(sys::here::saveFile(near + "/zero.bin", std::string("needle\0", 7), err));
    CHECK(sys::here::saveFile(near + "/n.ipynb", R"({"cells": [{"cell_type": "code", "id": "a", "metadata": {}, "outputs": [], "source": ["x = 1\n", "needle = 2"]}], "metadata": {}, "nbformat": 4, "nbformat_minor": 5})", err));
    CHECK(list().size() == 302);
    for (auto& [q, o] : std::vector<std::pair<std::string, FindOptions>>{{"needle", {}}, {"needle", {true, false, false}}, {"needle", {false, true, false}}, {"N[e]+dle ([0-9]+)$", {true, false, true}}, {"n\xc3\xa4hen", {}}, {"not there", {}}})
        EQ(look(p + "/many", files, q, o), look(near, files, q, o));
    CHECK(look(p + "/many", files, "needle").find("n.ipynb:2:0-6+0 needle = 2") != std::string::npos);
    EQ(look(p + "/many", files, "needle 4", {}, {{"f4.txt", "nothing"}, {"f400.txt", "needle 4"}, {"f2.txt", "a needle 4"}}).substr(0, 25), "deep/f41.txt:0:0-8+0 Need");
    EQ(look(p + "/many", files, "needle 299", {}, {{"f2.txt", "a needle 299"}}), "deep/f299.txt:0:0-10+0 Needle 299\nf2.txt:0:2-12+0 a needle 299\n");
    { auto r = look(p + "/many", files, "needle", {}, {{"f2.txt", "needle needle"}}, 50); CHECK(std::count(r.begin(), r.end(), '\n') >= 50 && std::count(r.begin(), r.end(), '\n') < 120); }
    {
        bool called = false;
        auto job = searchFiles(p + "/many", files, "needle", {}, [&](auto, bool) { called = true; });
        job->stop();
        pump([] { return false; }, 300);
        CHECK(!called);
    }
    // The list: only what is new comes over
    CHECK(sys::here::saveFile(near + "/a new.txt", "needle", err) && sys::here::saveFile(near + "/zz.txt", "needle", err));
    sys::here::removeFile(near + "/f0.txt");
    list();
    CHECK(files.size() == 303 && files[0] == "a new.txt" && files.back() == "zz.txt" && std::is_sorted(files.begin(), files.end()) && !std::binary_search(files.begin(), files.end(), std::string("f0.txt")));
    CHECK(list().size() == 303 && look(p + "/many", files, "needle", {true, true, false}).find("a new.txt:0:0-6") == 0);
    CHECK(list({"deep"}).size() == 153 && look(p + "/many", files, "Needle 1", {true, false, false}).find("deep") == std::string::npos && list().size() == 303);
    // Replacing
    {
        std::map<std::string, std::vector<SearchHit>> by;
        std::vector<SearchHit> hits;
        done = false;
        searchFiles(p + "/many", files, "Needle 2", {true, false, false}, [&](auto h, bool all) { for (auto& x : h) by[x.path].push_back(x); done = all; });
        CHECK(pump([&] { return done; }, 9000) && by.size() == 111 - 0);
        std::vector<FileReplaced> r;
        done = false;
        replaceInFiles(p + "/many", by, "Needle 2", {true, false, false}, "Pin 2", [&](auto x) { r = std::move(x); done = true; });
        CHECK(pump([&] { return done; }, 9000) && r.size() == by.size() && std::all_of(r.begin(), r.end(), [](auto& x) { return x.count == 1 && x.error.empty() && startsWith(x.after, "Pin 2"); }));
        CHECK(sys::here::readFile(near + "/f2.txt", text, err) && startsWith(text, "Pin 2\n"));
    }

    // Programs
    const std::string python = sys::kWindows ? "python" : "python3";
    auto run = [&](std::vector<std::string> argv, std::string in = "", int ms = 20000) {
        done = false;
        int code = 0;
        runAsync(argv, p + "/sub", in, [&](int c, std::string o) { code = c; text = o; done = true; }, ms, true);
        CHECK(pump([&] { return done; }, 25000));
        return code;
    };
    CHECK(run({python, "-c", "import sys, os; print(os.path.basename(os.getcwd()), sys.stdin.read(), open(sys.argv[1]).read()); open('made', 'w'); sys.exit(3)", p + "/sub/b.txt"}, "in\xc3\xa4") == 3);
    EQ(trim(text), "sub in\xc3\xa4 two");
    CHECK(fileExists(p + "/sub/made"));  // known at once, and not a second later
    CHECK(run({"VALUE=7", python, "-c", "import os; print(os.environ['VALUE'])"}) == 0 && trim(text) == "7");
    CHECK(run({"no-such-program"}) == -1 && text.find("not installed") != text.npos);
    CHECK(run({python, "-c", "import time; time.sleep(30)"}, "", 300) == -2);
    text.clear();
    std::mutex lock;
    int status = -7;
    auto proc = Process::start({python, "-u", "-c", "import sys\nfor l in sys.stdin: print('got', l.strip())\nsys.exit(0)"}, p, [&](const char* s, size_t n) { std::lock_guard g(lock); text.append(s, n); }, [&](int s) { std::lock_guard g(lock); status = s; }, err);
    CHECK(proc != nullptr);
    if (proc) {
        proc->write("a\n"); proc->write("b\n"); proc->closeInput();
        CHECK(pump([&] { std::lock_guard g(lock); return status == 0; }, 9000) && text.find("got a") != text.npos && text.find("got b") != text.npos);
    }
    CHECK(!Process::start({"no-such-program"}, p, [](const char*, size_t) {}, nullptr, err) && err.find("not installed") != err.npos);

    // A terminal
    auto t = Terminal::start("", p, 80, 24, err);
    CHECK(t != nullptr);
    if (t) {
        EQ(t->name, shellName());
        auto shown = [&](const std::string& what) { for (int i = 0; i < t->screen.lineTotal(); i++) if (rowText(t->screen.lineAt(i)).find(what) != std::string::npos) return true; return false; };
        pump([] { return false; }, 700);
        t->write("echo in-$((40+2)) 2>&1\r");
        if (!sys::kWindows) CHECK(pump([&] { return shown("in-42"); }, 9000));
        CHECK(!t->busy());
        t->write(python + " -c \"import time; [print('x' * 70) for i in range(60000)]; print('all' + 'done'); time.sleep(2)\"\r");
        CHECK(pump([&] { return shown("alldone"); }, 30000) && t->busy());  // more than what may be on its way at once
        t->resize(100, 30);
        CHECK(pump([&] { return !t->busy(); }, 9000));
        t->write("exit\r");
        CHECK(pump([&] { return t->exited; }, 9000));
        t.reset();
    }

    // Tools and project files, which are looked for over there: the same answers as here
    {
        const std::string q = home + "/q", far = remote::outer("box", q);
        auto put = [&](const std::string& f, const std::string& t) { sys::here::makeFolders(dirName(q + "/" + f)); CHECK(sys::here::saveFile(q + "/" + f, t, err)); };
        put("tests/test_a.py", "import unittest\ndef test_one(): pass\nclass TestB(unittest.TestCase):\n    def test_two(self): pass\n");
        put("tests/other.py", "def test_no(): pass\n");
        put("skipped/test_c.py", "def test_no(): pass\n");
        put("out/CMakeCache.txt", "");
        put("out/CTestTestfile.cmake", "");
        put("lisp/a.lisp", "(defun area (w) w)\n  (defmacro with-area (x) x)\n");
        put("lisp/b.lisp", "(defvar *area* 1)\n");
        put(".venv/pyvenv.cfg", "version = 3.12.1\n");
        std::string program;
        if (sys::kWindows) put("out/tool.exe", "x"), program = q + "/out/tool.exe";
        else { program = q + "/out/tool"; CHECK(sys::here::duplicate(NIB_PROGRAM, program, err)); }
        auto show = [&](const std::string& root) {
            std::string r;
            auto t = findTests(root, {"skipped"});
            CHECK(t.has_value());
            if (t) {
                for (auto& f : t->python) { r += f.path + ":"; for (auto& x : f.tests) r += " " + x.name + "@" + std::to_string(x.line); r += "\n"; }
                for (auto& b : t->builds) r += b + "\n";
            }
            for (auto& x : builtPrograms(root)) r += x + "\n";
            for (auto& d : lispDefinitions(root, {"lisp/a.lisp", "lisp/b.lisp"}, {{"lisp/b.lisp", "\n(defun new-area () 1)"}}, "area")) r += d.name + " " + d.form + " " + d.path + " " + std::to_string(d.line) + ":" + std::to_string(d.column) + "\n";
            return r;
        };
        done = false;
        indexFiles(far, {}, [&](auto) { done = true; });
        CHECK(pump([&] { return done; }, 9000));
        std::string here = show(q), there = show(far);
        for (size_t i = 0; (i = there.find("nib-ssh://box", i)) != there.npos;) there.erase(i, sys::kWindows ? 14 : 13);  // …/C:/x
        auto lines = [](std::string s) { auto v = split(s, '\n'); std::sort(v.begin(), v.end()); return v; };
        if (lines(here) != lines(there)) printf("here:\n%s\nthere:\n%s\n", here.c_str(), there.c_str());
        CHECK(lines(here) == lines(there) && here.find("TestB::test_two@3") != here.npos && here.find(nameOf(program) + "\n") != here.npos && here.find("new-area defun lisp/b.lisp 1:7") != here.npos);
        CHECK(systemOf(far) == sys::kSystem && homeOf(far) == remote::outer("box", remote::about("box").home));
        CHECK(fileExists(findTool(far, {"no-such-program", python})) && findTool(far, {"no-such-program"}).empty());  // the PATH over there may be another
        CHECK(toolFor(far, {"/no/such/clangd", "-x"}) == std::vector<std::string>({sys::kWindows ? "/no/such/clangd" : "clangd", "-x"}) && toolFor(q, {"/no/such/clangd"})[0] == "/no/such/clangd");
        EQ(besides(far, "a/b.py"), far + "/a/b.py");
        EQ(besides(far, "/a/b.py"), "nib-ssh://box/a/b.py");
        EQ(besides(far, "C:/a.py"), "nib-ssh://box/C:/a.py");
        auto env = pythonEnv(far);
        CHECK(env.version == "3.12" && env.source == far + "/.venv/pyvenv.cfg" && findPython(far, "9.9").empty() && findPython(q, "3.12").empty() == findPython(far, "3.12").empty());
        std::string work = workFolder(far, "nib-debug");
        CHECK(remote::is(work) && isDir(work) && sys::here::isAbsolute(remote::inner(work)));
        CHECK(sys::saveFile(work + "/program", "x", err));
        dropFolder(work);
        CHECK(!sys::here::fileInfo(remote::inner(work)));
        CHECK(toolHint(far, "ruff").empty() == sys::installHint("ruff").empty());

        // Linters. What a file of Lisp does while it is compiled must not reach anything over there
        if (!sys::kWindows && !findProgram("sbcl").empty() && sys::canConfine()) {
            std::vector<Diagnostic> got;
            done = false;
            lintLisp("sbcl", RES "/lint/lint.lisp", "(eval-when (:compile-toplevel) (with-open-file (s \"" + q + "/broken\" :direction :output) (print 1 s)))\n(defun g () (nope 2))\n", [&](auto d, auto e) { got = d; EQ(e, ""); done = true; }, far + "/a.lisp");
            CHECK(pump([&] { return done; }, 15000) && !got.empty() && !sys::here::fileInfo(q + "/broken"));
        }
        if (!findProgram("chktex").empty()) {
            size_t n = 0;
            done = false;
            lintTex("chktex", "\\section{One\n", [&](auto d, auto e) { n = d.size(); EQ(e, ""); done = true; }, far + "/a.tex");
            CHECK(pump([&] { return done; }, 15000) && n);
        }
        // A language server over there
        if (!findProgram("clangd").empty()) {
            put("src/a b.h", "struct Mesh { int sides; };\n");
            put("src/a.cpp", "");
            const std::string text = "#include \"a b.h\"\nint main() { Mesh m; int x = \"nib-ssh://box/no\"; }\n", path = far + "/src/a.cpp";
            Document d;
            d.setText(text);
            auto c = std::make_shared<LspClient>("clangd", std::vector<std::string>{"clangd"}, far);
            std::string said, where;
            c->onDiagnostics = [&](auto& p, int, auto list) { if (p == path) for (auto& x : parseDiagnostics(d, list, "")) said += x.message; };
            CHECK(c->start(err));
            c->openDoc(path, "cpp", text);
            CHECK(pump([&] { return said.find("annot initialize") != said.npos; }, 25000));
            c->request("textDocument/definition", Json::object({{"textDocument", Json::object({{"uri", pathToUri(path)}})}, {"position", lspPos(d, {1, 14})}}), [&](const Json& r, const std::string&) { where = uriToPath((r.isArray() ? r.a.empty() ? Json() : r.a[0] : r)["uri"].str("?")); if (where.empty()) where = "?"; });
            CHECK(pump([&] { return !where.empty(); }, 9000));
            EQ(where, far + "/src/a b.h");
            c->shutdown();
        }
    }

    // The way there breaks
    CHECK(list().size() == 303);
    auto keep = sys::fileInfo(p + "/a.txt");
    done = false;
    int code = 0;
    runAsync({python, "-c", "import time; time.sleep(30)"}, p, "", [&](int c, std::string) { code = c; done = true; }, 60000);
    CHECK(sys::here::saveFile(home + "/cut", "", err) && pump([&] { return lost == 1 && done; }, 5000) && code == -1);
    CHECK(remote::state("box") == remote::State::Lost && !sys::saveFile(p + "/a.txt", "", err) && err == "not connected to box");
    CHECK(keep && fileExists(p + "/a.txt") && listDir(p).size() == 6 && !remote::look(p, err));  // what is known stays
    CHECK(list().size() == 303 && look(p + "/many", files, "needle") == "not connected to box");
    asked = 0;
    CHECK(connect("box", why) && asked == 0 && sys::readFile(p + "/sub/b.txt", text, err) && text == "two");  // the helper is there by now
    remote::disconnect("box");
    CHECK(remote::state("box") == remote::State::Off && !fileExists(p));

    // What ssh wants to know
    reply = "open sesame";
    CHECK(connect("asks", why) && asked == 1 && question == "me@asks's password: ");
    remote::disconnect("asks");
    asked = 0;
    CHECK(!connect("noshell", why) && asked == 1);  // it is tried once more, as Windows, without asking again
    reply = "wrong";
    CHECK(!connect("asks", why) && why.find("Permission denied") != why.npos);
    reply.reset();
    CHECK(!connect("asks", why));
    reply = "yes";
    CHECK(connect("new", why) && question.find("SHA256:abc") != question.npos);
    remote::disconnect("new");
    // An ssh that can only ask in a terminal is not left waiting there
    asked = 0;
    version = "OpenSSH_for_Windows_8.1p1, LibreSSL 3.0.2";
    CHECK(!connect("asks", why) && asked == 0 && remote::refused(why) && why.find("older than 8.4") != why.npos);
    CHECK(connect("box", why));
    version = "OpenSSH_8.4p1";
    reply = "open sesame";
    CHECK(connect("asks", why) && asked == 1);
    remote::disconnect("asks");

    // After a loss, what was seen stays until there is a new connection, also while one is tried in vain
    const int before2 = lost;
    CHECK(isDir(p + "/sub") && sys::saveFile(home + "/down", "x", err) && sys::saveFile(home + "/cut", "", err) && pump([&] { return lost == before2 + 1; }, 9000));
    quiet = true;
    CHECK(!connect("box", why) && why.find("refused") != why.npos && !remote::refused(why) && remote::state("box") == remote::State::Lost && remote::known(p + "/sub") && isDir(p + "/sub"));
    CHECK(sys::saveFile(home + "/down", "", err));
    bool first = true;  // somebody who asks for it goes before a quiet attempt
    remote::Options slow;
    slow.program = "NIB_FAKE_HOME=" + home;
    slow.arguments = {findProgram(sys::kWindows ? "python" : "python3"), FAKE_SSH};
    slow.helpers = HELPERS;
    slow.quiet = true;
    remote::connect("box", slow, [&](bool y, std::string w) { first = y || !w.empty(); });
    CHECK(remote::state("box") == remote::State::Connecting && remote::known(p + "/sub"));
    quiet = false;
    CHECK(connect("box", why) && !first && remote::state("box") == remote::State::On && !remote::known(p + "/sub") && isDir(p + "/sub"));
    remote::disconnect("box");
    CHECK(remote::state("box") == remote::State::Off);
    if (!sys::kWindows || !findProgram("sh").empty()) {
        auto box = [&](const std::string& name) {
            remote::Options o;
            o.program = "NIB_FAKE_HOME=" + home;
            o.arguments = {findProgram(sys::kWindows ? "python" : "python3"), FAKE_DOCKER};
            o.user = "dev";
            o.variables = {"HELLO=a b"};
            o.helpers = HELPERS;
            bool done = false, ok = false;
            remote::connect(remote::ofContainer(name), o, [&](bool y, std::string w) { ok = y; why = w; done = true; });
            CHECK(pump([&] { return done; }, 40000));
            return ok;
        };
        CHECK(!box("nowhere") && why.find("No such container") != why.npos && remote::refused(why));
        CHECK(!box("old") && why.find("is not running") != why.npos && remote::refused(why));
        const bool ok = box("web");
        CHECK(ok);
        if (!ok) printf("%s\n", why.c_str());
        const std::string w = remote::outer("container=web", sys::realPath(home));
        std::string env;
        bool ran = false;
        if (ok) {
            runAsync(sys::kWindows ? std::vector<std::string>{"cmd", "/c", "echo %BOX% %BOX_USER% %HELLO%"} : std::vector<std::string>{"sh", "-c", "echo $BOX $BOX_USER $HELLO"}, w, "", [&](int, std::string out) { env = trim(out); ran = true; });
            CHECK(pump([&] { return ran; }, 9000));
            EQ(env, "web dev a b");
            CHECK(sys::saveFile(w + "/box.txt", "in\n", err) && sys::readFile(home + "/box.txt", text, err) && text == "in\n");
        }
        remote::disconnect("container=web");
        CHECK(!sys::readFile(w + "/box.txt", text, err) && err == "not connected to web");
    }
    // Whoever leaves while Nib connects leaves nothing behind
    runHere({findProgram(NIB_TESTS), "leaving"}, "", "", [&](int status, std::string out) { CHECK(status == 0); why = trim(out); first = false; }, 20000);
    first = true;
    CHECK(pump([&] { return !first; }, 20000) && !why.empty());
    // No folder with a question of ssh stays behind
    std::string left;
    CHECK(pump([&] {
        left.clear();
        for (auto& e : sys::entries(dirName(dir))) if (startsWith(e.name, "nib-ssh-") && !already.count(e.name)) left += " " + e.name;
        return left.empty();
    }, 5000));
    if (!left.empty()) printf("left:%s\n", left.c_str());
}
#endif
// Usage: nib_tests [group...]. Groups are independent, so ctest -j runs them side by side.
#ifdef HELPERS
static int leaving() {
    remote::Options o;
    o.program = findProgram(sys::kWindows ? "python" : "python3");
    o.arguments = {"-c", "import time; time.sleep(3)"};
    o.helpers = HELPERS;
    remote::connect("box", o, [](bool, std::string) {});
    printf("left\n");
    return 0;
}
#endif
int main(int argc, char** argv) {
#ifdef HELPERS
    if (argc == 2 && !strcmp(argv[1], "leaving")) return leaving();
#endif
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    postMain = [](std::function<void()> f) { std::lock_guard l(qm); queue.push_back(std::move(f)); };
    std::string dir = sys::tempFolder("nib-test");
    if (dir.empty()) { printf("no temporary folder\n"); return 1; }
    std::vector<std::string> groups(argv + 1, argv + argc);
    if (groups.empty()) groups = {"unit", "git", "shell", "lisp", "tex", "clangd", "pyright-langserver", "ruff", "bench"};
    for (auto& g : groups) {
        if (g == "unit") { testJson(); testText(); testEditing(); testFind(); testRegexThreads(); testFStrings(); testRandomEdits(); testWrap(); testDiff(); testNotebook(dir); testTabOut(); testFolding(); testSnippets(); testHtml(); testGrid(); testFiles(dir); testConfig(dir); testScreen(); testProject(dir + "/evil"); testPrograms(dir); testPatterns(); testGraph(); testMerge(); testInbox(dir); testUnsaved(dir); testReplaceInFiles(dir + "/replace"); testPlugins(dir); testVim(dir); testGuests(dir); }
        else if (g == "git") testGit(dir);
        else if (g == "shell") testShell(dir);
        else if (g == "devbox") testDevbox(dir);
#ifdef HELPERS
        else if (g == "remote") testRemote(dir);
        else if (g == "realssh") testRealSsh(dir);
#endif
        else if (g == "lisp") testLisp();
        else if (g == "tex") testTex();
        else if (g == "formulas") testFormulas();
        else if (g == "bench") benchmark();
        else testLsp(dir, g);
    }
    std::error_code ignored;
    std::filesystem::remove_all(sys::native(dir), ignored);
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
