#include <set>
#include <cmath>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <random>
#include <thread>
#include "inbox.h"
#include "config.h"
#include "editor.h"
#include "lisplint.h"
#include "lsp.h"
#include "formula.h"
#include "git.h"
#include "grid.h"
#include "project.h"
#include "programs.h"
#include "python.h"
#include "system.h"
#include "terminal.h"
#include "texlint.h"
#include "texpreview.h"
#include "text.h"

static int fails = 0, checks = 0;
#define CHECK(c) (checks++, (c) ? void() : (fails++, void(printf("%s:%d FAILED %s\n", __FILE__, __LINE__, #c))))
template <class A, class B> void eq(const A& a, const B& b, int line) {
    checks++;
    if (a == b) return;
    fails++;
    printf("line %d FAILED\n  got:  [%s]\n  want: [%s]\n", line, std::string(a).c_str(), std::string(b).c_str());
}
#define EQ(a, b) eq(std::string(a), std::string(b), __LINE__)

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
static void testTabOut() {
    auto tab = [](const char* from, const char* lang = "cpp") { Ed e(from, lang); e->tab(); return e.show(); };
    EQ(tab("f(\"ab|\");"), "f(\"ab\"|);"); EQ(tab("f(\"ab\"|);"), "f(\"ab\")|;"); EQ(tab("f()|;"), "f();|"); EQ(tab("v[1|] = 2;"), "v[1]| = 2;");
    EQ(tab("f(a|b)"), "f(a |b)"); EQ(tab("    |}"), "        |}"); EQ(tab("x|"), "x   |"); EQ(tab("|)"), "    |)");
    EQ(tab("a |= 1"), "a   |= 1"); EQ(tab("a|= 1"), "a=| 1");
    EQ(tab("f(a|)\ng(b|)"), "f(a)|\ng(b)|"); EQ(tab("f(a|)\ng|"), "f(a |)\ng   |");
    EQ(tab("$x|$", "latex"), "$x$|"); EQ(tab("\\left(x|\\right)", "latex"), "\\left(x\\right)|"); EQ(tab("\\left\\{x|\\right\\} y", "latex"), "\\left\\{x\\right\\}| y"); EQ(tab("\\[x|\\]", "latex"), "\\[x\\]|"); EQ(tab("a|\\alpha", "latex"), "a   |\\alpha");
    Ed off("f(a|)"); off->opt.tabOut = false; off->tab(); EQ(off.show(), "f(a |)");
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
    srand(3);
    for (int k = 0; k < 4000; k++) {
        int c = g.count();
        if (c < 12 && rand() % 2) { Side s = (Side)(1 + rand() % 4); int at = rand() % c, i = g.splitWithin(at, s, {0, 0, 1200, 900}, 20, 20); CHECK(i < 0 ? g.count() == c : i == at + (s == Side::Right || s == Side::Down) && g.count() == c + 1); }
        else { g.remove(rand() % c); CHECK(g.count() == std::max(1, c - 1)); }
        g.moveDivider(rand() % 6, (float)(rand() % 1200), {0, 0, 1200, 900}, 20, 20);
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
    { auto m = diffMarks(notebookLines(file), *d); CHECK(std::count_if(m.begin(), m.end(), [](char c) { return c != 0; }) == 1); }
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
    auto run = [](std::vector<std::string> base, const std::string& now) { Document d; d.setText(now); auto m = diffMarks(base, d); std::string s; for (char c : m) s += "-AMD"[(int)c]; return s; };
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
    writeTextFile(dir + "/evil/.nib/settings.json", "{\"editor.tabSize\": 3, \"terminal.shell\": \"/tmp/x\", \"lint.sbclPath\": \"/tmp/x\", \"notebook.python\": \"/tmp/x\", \"commands\": {\"run\": \"/tmp/x\"}, \"languages\": {\"python\": {\"servers\": [[\"/tmp/x\"]]}}}");
    c.load(dir + "/evil");
    CHECK(c.problems.size() == 5 && slashLine(c.settings.commands["run"], "/a/x.py", "x.py", "python")->line == "${python} ${file}" && c.settings.notebookPython.empty() && c.settings.tabSize == 3 && c.settings.shell.empty() && c.settings.sbcl == "sbcl" && c.settings.languages["python"].servers[0][0] == "pyright-langserver");
    writeTextFile(c.keysPath(), "[{\"key\":\"cmd+shift+x\",\"command\":\"a.b\",\"when\":\"x\"},{\"key\":\"" + std::string(sys::kWindows ? "ctrl+d" : "cmd+d") + "\",\"command\":\"-editor.action.addSelectionToNextFindMatch\"}]");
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
    auto has = [&](const std::string& w) { for (int i = 0; i < t->screen.lineTotal(); i++) if (rowText(t->screen.lineAt(i)) == w) return true; return false; };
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
// Programs behind launcher scripts, as npm installs them. Nothing from the current folder may start instead.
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
        Document d; d.setText(is); d.base = split(was, '\n'); d.hasBase = true;
        DiffView v;
        addChanges(v, "x", d.base, d);
        for (auto& r : v.rows) {
            if (r.oldNo) EQ(r.text, d.base[r.oldNo - 1]);
            if (r.newNo) EQ(r.text, d.line(r.newNo - 1));
        }
        for (int k = 0; k < 40; k++) {
            auto marks = diffMarks(d.base, d, &d.baseLine);
            int at = -1;
            for (int i = 0; i < d.lineCount(); i++) if (marks[i]) at = i;
            if (at < 0) break;
            auto b = changeAt(d, at);
            CHECK(b.any());
            d.apply({revertEdit(d, b)});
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
    std::string text = finishView(v);
    EQ(v.rows[0].text, "Second");
    CHECK(text.find("gone.txt  deleted  +0 \u22121\nbye") != std::string::npos);
    CHECK(text.find("sub/a b.txt \u2192 " + name + "  +2 \u22121") != std::string::npos);
    CHECK(text.find("-- tail") != std::string::npos);
    int at = v.rowFor(name, 20);
    EQ(v.rows[at].text, "line XX"); CHECK(v.rows[at].kind == '+' && v.rows[at].from == 5 && v.rows[at].to == 7 && v.rows[at].newNo == 20);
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
// Usage: nib_tests [group...]. Groups are independent, so ctest -j runs them side by side.
int main(int argc, char** argv) {
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    postMain = [](std::function<void()> f) { std::lock_guard l(qm); queue.push_back(std::move(f)); };
    std::string dir = sys::tempFolder("nib-test");
    if (dir.empty()) { printf("no temporary folder\n"); return 1; }
    std::vector<std::string> groups(argv + 1, argv + argc);
    if (groups.empty()) groups = {"unit", "git", "shell", "lisp", "tex", "clangd", "pyright-langserver", "ruff", "bench"};
    for (auto& g : groups) {
        if (g == "unit") { testJson(); testText(); testEditing(); testFind(); testFStrings(); testRandomEdits(); testDiff(); testNotebook(dir); testTabOut(); testGrid(); testFiles(dir); testConfig(dir); testScreen(); testProject(dir + "/evil"); testPrograms(dir); testInbox(dir); }
        else if (g == "git") testGit(dir);
        else if (g == "shell") testShell(dir);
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
