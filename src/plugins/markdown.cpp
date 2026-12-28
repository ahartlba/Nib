// A preview of Markdown that follows what is typed. Nib formats the text itself, as it does for notebooks.
#include <map>
#include "kit.h"

namespace {
using namespace kit;
struct Shown { NibDoc doc = 0; std::string path, title; bool open = false, waiting = false; int timer = 0; };
struct Preview {
    std::map<std::string, Shown> all;  // by key: the path, or the number of a file without one
    std::string keyOf(NibDoc d) { std::string p = info(d, NIB_INFO_PATH); return p.empty() ? "new " + std::to_string(d) : p; }
    void send(const std::string& key, Shown& s, int at, int flags) {
        std::string text = flags & NIB_SHOW_KEEP ? "" : textOf(s.doc, 0, nib_lines(s.doc)), folder = s.path.substr(0, s.path.rfind('/'));
        nib_markdown(key.data(), (uint32_t)key.size(), s.title.data(), (uint32_t)s.title.size(), folder.data(), (uint32_t)folder.size(), text.data(), (uint32_t)text.size(), at, flags);
    }
    void show(NibDoc d, int line, bool beside) {
        std::string key = keyOf(d);
        auto& s = all[key];
        s.doc = d; s.open = true;
        s.path = info(d, NIB_INFO_PATH);
        s.title = "Preview: " + (s.path.empty() ? "Untitled" : baseName(s.path));
        send(key, s, line, NIB_SHOW_OPEN | NIB_SHOW_GO | (beside ? NIB_SHOW_BESIDE : 0));
    }
    std::string of(NibDoc d) { for (auto& [k, s] : all) if (s.doc == d && s.open) return k; return ""; }
    void event(const NibEvent& e) {
        switch (e.kind) {
            case NIB_COMMAND: {
                std::string page = info(0, NIB_INFO_PAGE);
                if (auto i = all.find(page); !e.doc && i != all.end()) { if (!i->second.path.empty()) open(i->second.path); return; }  // back to the text
                if (!e.doc || info(e.doc, NIB_INFO_LANGUAGE) != "markdown") return toast("This is not a Markdown file");
                return show(e.doc, e.range.end.line, e.id == 1);
            }
            case NIB_DOC_CHANGE: if (auto k = of(e.doc); !k.empty()) { auto& s = all[k]; if (!s.waiting) { s.waiting = true; s.timer = nib_timer(80); } } break;
            case NIB_TIMER: for (auto& [k, s] : all) if (s.waiting && s.timer == e.id) { s.waiting = false; if (s.doc && s.open) send(k, s, 0, 0); } break;
            case NIB_VIEW: if (setting("markdown.preview.scrollWithEditor")) if (auto k = of(e.doc); !k.empty()) send(k, all[k], e.range.start.line, NIB_SHOW_GO | NIB_SHOW_KEEP); break;
            case NIB_DOC_OPEN: if (auto i = all.find(keyOf(e.doc)); i != all.end() && i->second.open) { i->second.doc = e.doc; send(i->first, i->second, 0, 0); } break;
            case NIB_DOC_CLOSE: for (auto& [k, s] : all) if (s.doc == e.doc) s.doc = 0; break;
            case NIB_PAGE: {
                auto i = all.find(said());
                if (i == all.end()) break;
                if (e.a < 0) all.erase(i); else if (!i->second.path.empty()) open(i->second.path + ":" + std::to_string(e.a + 1));
                break;
            }
            default: break;
        }
    }
};
std::unique_ptr<Preview> preview;
}

extern "C" NIB_PLUGIN(markdown) {
    (void)text;
    if (e->kind == NIB_START) preview = std::make_unique<Preview>();
    if (preview) preview->event(*e);
    if (e->kind == NIB_STOP) preview.reset();
    return 0;
}
