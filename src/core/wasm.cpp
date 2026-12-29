#include "wasm.h"
#include "system.h"
#ifdef NIB_WASM
#define WASM_API_EXTERN  // looked up while Nib runs, never linked
#include "wasmtime.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

static thread_local std::string tWhy;
void stopWasmPlugin(const std::string& why) { if (tWhy.empty()) tWhy = why; }

#define WASM_FUNCTIONS(X) X(wasm_config_new) X(wasm_engine_new_with_config) X(wasm_engine_delete) X(wasm_byte_vec_delete) X(wasm_valtype_new) X(wasm_valtype_vec_new) \
    X(wasm_functype_new) X(wasm_functype_delete) X(wasm_trap_message) X(wasm_trap_delete) X(wasmtime_config_epoch_interruption_set) X(wasmtime_config_max_wasm_stack_set) \
    X(wasmtime_config_signals_based_traps_set) X(wasmtime_config_wasm_memory64_set) X(wasmtime_config_wasm_threads_set) X(wasmtime_config_memory_reservation_set) \
    X(wasmtime_engine_increment_epoch) X(wasmtime_module_new) X(wasmtime_module_delete) X(wasmtime_linker_new) X(wasmtime_linker_delete) X(wasmtime_linker_define_func_unchecked) \
    X(wasmtime_linker_instantiate) X(wasmtime_store_new) X(wasmtime_store_delete) X(wasmtime_store_context) X(wasmtime_store_limiter) X(wasmtime_context_set_epoch_deadline) \
    X(wasmtime_instance_export_get) X(wasmtime_func_call) X(wasmtime_caller_context) X(wasmtime_memory_data) X(wasmtime_memory_data_size) X(wasmtime_error_message) \
    X(wasmtime_error_delete) X(wasmtime_trap_new) X(wasmtime_trap_code)

namespace {
struct Api {
#define X(name) decltype(&::name) name;
    WASM_FUNCTIONS(X)
#undef X
    bool load(const std::string& path, std::string& error) {
        void* lib = sys::openLibrary(path, error);  // stays loaded
        if (!lib) return false;
        bool all = true;
#define X(name) all &= (name = (decltype(name))sys::symbol(lib, #name)) != nullptr;
        WASM_FUNCTIONS(X)
#undef X
        if (!all) error = "it is another version";
        return all;
    }
};
struct Engine : WasmEngine {
    Api api;
    wasm_engine_t* engine = nullptr;
    int limit;
    std::mutex m;
    std::condition_variable cv;
    bool quit = false, active = false, stopped = false, asleep = false;
    std::chrono::steady_clock::time_point until;
    std::thread watch;

    ~Engine() override {
        { std::lock_guard l(m); quit = true; }
        cv.notify_all();
        if (watch.joinable()) watch.join();
        if (engine) api.wasm_engine_delete(engine);
    }
    void interrupt() override {
        std::lock_guard l(m);
        stopped = true;
        api.wasmtime_engine_increment_epoch(engine);
    }
    // Ends calls that take too long. Sleeps while no plugin runs.
    void run() {
        std::unique_lock l(m);
        while (!quit) {
            if (!active) { asleep = true; cv.wait(l); asleep = false; continue; }
            if (std::chrono::steady_clock::now() >= until) { active = false; api.wasmtime_engine_increment_epoch(engine); continue; }
            cv.wait_until(l, until);
        }
    }
    bool begin() {
        std::lock_guard l(m);
        until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit);
        active = true;
        if (asleep) cv.notify_all();
        return !stopped;
    }
    void end() { std::lock_guard l(m); active = false; }
};

struct Plugin;
// What a function of the interface was called with. Everything a plugin hands over is checked here.
struct Args {
    wasmtime_val_raw_t* v;
    uint8_t* memory;
    uint64_t size;
    bool bad = false;
    int32_t i(int n) const { return v[n].i32; }
    uint32_t u(int n) const { return (uint32_t)v[n].i32; }
    template <class T> T* at(int n, uint64_t count) {
        uint64_t place = u(n), bytes = count * sizeof(T);
        if (!count) return (T*)memory;  // nothing is read or written there
        if (place > size || bytes > size - place || place % alignof(T)) { bad = true; return nullptr; }
        return (T*)(memory + place);
    }
};
struct Import { const char* name; int params; bool result; int32_t (*call)(Args&); };
#define CALL(x) return a.bad ? 0 : (int32_t)(x);
#define DO(x) if (!a.bad) x; return 0;
const Import kImports[] = {
    {"text", 5, true, [](Args& a) -> int32_t { auto* out = a.at<char>(3, a.u(4)); CALL(nib_text(a.i(0), a.i(1), a.i(2), out, a.u(4))) }},
    {"lines", 1, true, [](Args& a) -> int32_t { CALL(nib_lines(a.i(0))) }},
    {"revision", 1, true, [](Args& a) -> int32_t { CALL(nib_revision(a.i(0))) }},
    {"front", 0, true, [](Args& a) -> int32_t { CALL(nib_front()) }},
    {"info", 4, true, [](Args& a) -> int32_t { auto* out = a.at<char>(2, a.u(3)); CALL(nib_info(a.i(0), a.i(1), out, a.u(3))) }},
    {"tokens", 5, true, [](Args& a) -> int32_t { auto* out = a.at<NibToken>(3, a.u(4)); CALL(nib_tokens(a.i(0), a.i(1), a.i(2), out, a.u(4))) }},
    {"edit", 6, false, [](Args& a) -> int32_t { auto* e = a.at<NibEdit>(2, a.u(3)); auto* t = a.at<char>(4, a.u(5)); DO(nib_edit(a.i(0), a.i(1), e, a.u(3), t, a.u(5))) }},
    {"select", 2, false, [](Args& a) -> int32_t { auto* r = a.at<NibRange>(1, 1); DO(nib_select(a.i(0), *r)) }},
    {"open", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_open(t, a.u(1))) }},
    {"option", 3, false, [](Args& a) -> int32_t { DO(nib_option(a.i(0), a.i(1), a.i(2))) }},
    {"marks", 9, false, [](Args& a) -> int32_t { auto* m = a.at<NibMark>(5, a.u(6)); auto* t = a.at<char>(7, a.u(8)); DO(nib_marks(a.i(0), a.i(1), a.i(2), a.i(3), a.i(4), m, a.u(6), t, a.u(8))) }},
    {"said", 2, true, [](Args& a) -> int32_t { auto* out = a.at<char>(0, a.u(1)); CALL(nib_said(out, a.u(1))) }},
    {"menu", 5, false, [](Args& a) -> int32_t { auto* i = a.at<NibItem>(1, a.u(2)); auto* t = a.at<char>(3, a.u(4)); DO(nib_menu(a.i(0), i, a.u(2), t, a.u(4))) }},
    {"ask", 7, false, [](Args& a) -> int32_t { auto* q = a.at<char>(1, a.u(2)); auto* d = a.at<char>(3, a.u(4)); auto* b = a.at<char>(5, a.u(6)); DO(nib_ask(a.i(0), q, a.u(2), d, a.u(4), b, a.u(6))) }},
    {"prompt", 5, false, [](Args& a) -> int32_t { auto* q = a.at<char>(1, a.u(2)); auto* t = a.at<char>(3, a.u(4)); DO(nib_prompt(a.i(0), q, a.u(2), t, a.u(4))) }},
    {"copy", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_copy(t, a.u(1))) }},
    {"panel", 6, false, [](Args& a) -> int32_t { auto* n = a.at<char>(0, a.u(1)); auto* p = a.at<NibPart>(2, a.u(3)); auto* t = a.at<char>(4, a.u(5)); DO(nib_panel(n, a.u(1), p, a.u(3), t, a.u(5))) }},
    {"field", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_field(t, a.u(1))) }},
    {"card", 5, false, [](Args& a) -> int32_t { auto* p = a.at<NibPart>(1, a.u(2)); auto* t = a.at<char>(3, a.u(4)); DO(nib_card(a.i(0), p, a.u(2), t, a.u(4))) }},
    {"page", 9, false, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* n = a.at<char>(2, a.u(3)); auto* r = a.at<NibRow>(4, a.u(5)); auto* t = a.at<char>(6, a.u(7)); DO(nib_page(k, a.u(1), n, a.u(3), r, a.u(5), t, a.u(7), a.i(8))) }},
    {"graph", 11, false, [](Args& a) -> int32_t { auto* n = a.at<char>(0, a.u(1)); auto* p = a.at<NibPoint>(2, a.u(3)); auto* l = a.at<NibLine>(4, a.u(5)); auto* m = a.at<NibName>(6, a.u(7)); auto* t = a.at<char>(8, a.u(9)); DO(nib_graph(n, a.u(1), p, a.u(3), l, a.u(5), m, a.u(7), t, a.u(9), a.i(10))) }},
    {"about", 5, false, [](Args& a) -> int32_t { auto* p = a.at<NibPart>(1, a.u(2)); auto* t = a.at<char>(3, a.u(4)); DO(nib_about(a.i(0), p, a.u(2), t, a.u(4))) }},
    {"sides", 9, false, [](Args& a) -> int32_t { auto* n = a.at<char>(1, a.u(2)); auto* r = a.at<NibSide>(3, a.u(4)); auto* b = a.at<NibBlock>(5, a.u(6)); auto* t = a.at<char>(7, a.u(8)); DO(nib_sides(a.i(0), n, a.u(2), r, a.u(4), b, a.u(6), t, a.u(8))) }},
    {"files", 4, false, [](Args& a) -> int32_t { auto* f = a.at<NibFile>(0, a.u(1)); auto* t = a.at<char>(2, a.u(3)); DO(nib_files(f, a.u(1), t, a.u(3))) }},
    {"status", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_status(t, a.u(1))) }},
    {"context", 3, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_context(t, a.u(1), a.i(2))) }},
    {"run", 8, true, [](Args& a) -> int32_t { auto* f = a.at<char>(0, a.u(1)); auto* x = a.at<char>(2, a.u(3)); auto* in = a.at<char>(4, a.u(5)); CALL(nib_run(f, a.u(1), x, a.u(3), in, a.u(5), a.i(6), a.i(7))) }},
    {"start", 5, true, [](Args& a) -> int32_t { auto* f = a.at<char>(0, a.u(1)); auto* x = a.at<char>(2, a.u(3)); CALL(nib_start(f, a.u(1), x, a.u(3), a.i(4))) }},
    {"send", 3, false, [](Args& a) -> int32_t { auto* t = a.at<char>(1, a.u(2)); DO(nib_send(a.i(0), t, a.u(2))) }},
    {"end", 1, false, [](Args& a) -> int32_t { DO(nib_end(a.i(0))) }},
    {"keys", 3, false, [](Args& a) -> int32_t { auto* t = a.at<char>(1, a.u(2)); DO(nib_keys(a.i(0), t, a.u(2))) }},
    {"again", 0, false, [](Args& a) -> int32_t { DO(nib_again()) }},
    {"caret", 1, false, [](Args& a) -> int32_t { DO(nib_caret(a.i(0))) }},
    {"join", 2, false, [](Args& a) -> int32_t { DO(nib_join(a.i(0), a.i(1))) }},
    {"markdown", 10, false, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* n = a.at<char>(2, a.u(3)); auto* f = a.at<char>(4, a.u(5)); auto* t = a.at<char>(6, a.u(7)); DO(nib_markdown(k, a.u(1), n, a.u(3), f, a.u(5), t, a.u(7), a.i(8), a.i(9))) }},
    {"stamp", 2, true, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); CALL(nib_stamp(t, a.u(1))) }},
    {"trash", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_trash(t, a.u(1))) }},
    {"reload", 1, false, [](Args& a) -> int32_t { DO(nib_reload(a.i(0))) }},
    {"set", 4, false, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* t = a.at<char>(2, a.u(3)); DO(nib_set(k, a.u(1), t, a.u(3))) }},
    {"pick", 7, false, [](Args& a) -> int32_t { auto* n = a.at<char>(1, a.u(2)); auto* i = a.at<NibItem>(3, a.u(4)); auto* t = a.at<char>(5, a.u(6)); DO(nib_pick(a.i(0), n, a.u(2), i, a.u(4), t, a.u(6))) }},
    {"toast", 3, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_toast(t, a.u(1), a.i(2))) }},
    {"command", 2, false, [](Args& a) -> int32_t { auto* t = a.at<char>(0, a.u(1)); DO(nib_command(t, a.u(1))) }},
    {"setting", 4, true, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* out = a.at<char>(2, a.u(3)); CALL(nib_setting(k, a.u(1), out, a.u(3))) }},
    {"store", 4, false, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* t = a.at<char>(2, a.u(3)); DO(nib_store(k, a.u(1), t, a.u(3))) }},
    {"stored", 4, true, [](Args& a) -> int32_t { auto* k = a.at<char>(0, a.u(1)); auto* out = a.at<char>(2, a.u(3)); CALL(nib_stored(k, a.u(1), out, a.u(3))) }},
    {"timer", 1, true, [](Args& a) -> int32_t { CALL(nib_timer(a.i(0))) }},
    {"read", 4, true, [](Args& a) -> int32_t { auto* p = a.at<char>(0, a.u(1)); auto* out = a.at<char>(2, a.u(3)); CALL(nib_read(p, a.u(1), out, a.u(3))) }},
};
#undef CALL
#undef DO

struct Plugin : WasmPlugin {
    std::shared_ptr<Engine> e;
    wasmtime_module_t* module = nullptr;
    wasmtime_linker_t* linker = nullptr;
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* ctx = nullptr;
    wasmtime_instance_t instance;
    wasmtime_memory_t memory;
    wasmtime_func_t place, handler;
    struct Link { Plugin* p; const Import* i; } links[std::size(kImports)];

    ~Plugin() override {
        if (store) e->api.wasmtime_store_delete(store);
        if (linker) e->api.wasmtime_linker_delete(linker);
        if (module) e->api.wasmtime_module_delete(module);
    }
    std::string text(wasmtime_error_t* x) {
        wasm_byte_vec_t v;
        e->api.wasmtime_error_message(x, &v);
        return take(v);
    }
    std::string take(wasm_byte_vec_t& v) {
        std::string s(v.data, v.size);
        while (!s.empty() && (!s.back() || s.back() == '\n')) s.pop_back();
        e->api.wasm_byte_vec_delete(&v);
        return s;
    }
    // True if all went well. Takes both.
    bool good(wasmtime_error_t* x, wasm_trap_t* trap, std::string& error) {
        if (x) { error = text(x); e->api.wasmtime_error_delete(x); }
        else if (trap) {
            wasmtime_trap_code_t code = 255;
            if (!tWhy.empty()) error = tWhy;
            else if (e->api.wasmtime_trap_code(trap, &code) && code == WASMTIME_TRAP_CODE_INTERRUPT) error = "it did not answer for " + std::to_string((e->limit + 999) / 1000) + " seconds";
            else if (code == WASMTIME_TRAP_CODE_UNREACHABLE_CODE_REACHED) error = "it gave up";
            else if (code == WASMTIME_TRAP_CODE_STACK_OVERFLOW) error = "its functions call each other without end";
            else { wasm_byte_vec_t v; e->api.wasm_trap_message(trap, &v); error = take(v); }
            e->api.wasm_trap_delete(trap);
        } else return true;
        size_t cause = error.rfind("\n    ");  // the reason comes last, after where it was
        if (cause != std::string::npos && error.find("Caused by:") != std::string::npos) error = error.substr(error.find_first_not_of(" 0123456789:", cause + 1));
        if (auto n = error.find('\n'); n != std::string::npos) error.resize(n);
        if (error.empty()) error = "an unknown reason";
        return false;
    }
    template <class F> bool guarded(std::string& error, F f) {
        tWhy.clear();
        e->api.wasmtime_context_set_epoch_deadline(ctx, 1);  // before begin, so that an interrupt cannot fall between
        wasm_trap_t* trap = nullptr;
        wasmtime_error_t* x = nullptr;
        bool may = e->begin();
        if (may) x = f(&trap);
        e->end();
        if (!may) { error = "Nib is closing"; return false; }
        return good(x, trap, error);
    }
    static wasm_trap_t* called(void* env, wasmtime_caller_t* caller, wasmtime_val_raw_t* v, size_t) {
        auto& l = *(Link*)env;
        auto& api = l.p->e->api;
        auto* c = api.wasmtime_caller_context(caller);
        Args a{v, api.wasmtime_memory_data(c, &l.p->memory), api.wasmtime_memory_data_size(c, &l.p->memory)};
        // While it starts, its memory is not known yet
        int32_t r = l.p->ready ? l.i->call(a) : 0;
        if (!l.p->ready) stopWasmPlugin("it called Nib before its first event");
        if (a.bad) stopWasmPlugin(std::string("it called nib_") + l.i->name + " with a place outside of its memory");
        if (!tWhy.empty()) return api.wasmtime_trap_new(tWhy.data(), tWhy.size());
        if (l.i->result) v[0].i32 = r;
        return nullptr;
    }
    bool ready = false;

    bool open(const std::string& code, std::string& error) {
        auto& api = e->api;
        if (!good(api.wasmtime_module_new(e->engine, (const uint8_t*)code.data(), code.size(), &module), nullptr, error)) return false;
        store = api.wasmtime_store_new(e->engine, nullptr, nullptr);
        ctx = api.wasmtime_store_context(store);
        api.wasmtime_store_limiter(store, 256 << 20, 100000, 1, 4, 1);
        linker = api.wasmtime_linker_new(e->engine);
        for (size_t i = 0; i < std::size(kImports); i++) {
            auto types = [&](int n) {
                wasm_valtype_t* t[12];
                for (int k = 0; k < n; k++) t[k] = api.wasm_valtype_new(WASM_I32);
                wasm_valtype_vec_t v;
                api.wasm_valtype_vec_new(&v, n, t);
                return v;
            };
            auto in = types(kImports[i].params), out = types(kImports[i].result);
            auto* type = api.wasm_functype_new(&in, &out);
            links[i] = {this, &kImports[i]};
            auto* x = api.wasmtime_linker_define_func_unchecked(linker, "nib", 3, kImports[i].name, strlen(kImports[i].name), type, called, &links[i], nullptr);
            api.wasm_functype_delete(type);
            if (!good(x, nullptr, error)) return false;
        }
        if (!guarded(error, [&](wasm_trap_t** t) { return api.wasmtime_linker_instantiate(linker, ctx, module, &instance, t); })) return false;
        auto get = [&](const char* name, wasmtime_extern_kind_t kind, wasmtime_extern_t& x) { return api.wasmtime_instance_export_get(ctx, &instance, name, strlen(name), &x) && x.kind == kind; };
        wasmtime_extern_t x;
        if (!get("memory", WASMTIME_EXTERN_MEMORY, x)) { error = "it has no memory for Nib to write to"; return false; }
        memory = x.of.memory;
        if (!get("nib_place", WASMTIME_EXTERN_FUNC, x)) { error = "it has no function nib_place"; return false; }
        place = x.of.func;
        if (!get("nib_event", WASMTIME_EXTERN_FUNC, x)) { error = "it has no function nib_event"; return false; }
        handler = x.of.func;
        ready = true;
        if (get("_initialize", WASMTIME_EXTERN_FUNC, x) && !guarded(error, [&](wasm_trap_t** t) { return api.wasmtime_func_call(ctx, &x.of.func, nullptr, 0, nullptr, 0, t); })) return false;
        return true;
    }
    bool event(const NibEvent& ev, std::string& error) override {
        return guarded(error, [&](wasm_trap_t** trap) -> wasmtime_error_t* {
            wasmtime_val_t in[2] = {}, out = {};
            if (auto* x = e->api.wasmtime_func_call(ctx, &place, nullptr, 0, &out, 1, trap); x || *trap) return x;
            uint32_t at = out.kind == WASMTIME_I32 ? (uint32_t)out.of.i32 : UINT32_MAX;
            uint64_t size = e->api.wasmtime_memory_data_size(ctx, &memory);
            if (at > size || sizeof ev > size - at) {
                stopWasmPlugin("nib_place returned a place outside of its memory");
                *trap = e->api.wasmtime_trap_new(tWhy.data(), tWhy.size());
                return nullptr;
            }
            memcpy(e->api.wasmtime_memory_data(ctx, &memory) + at, &ev, sizeof ev);
            in[0].kind = in[1].kind = WASMTIME_I32;
            in[0].of.i32 = (int32_t)at;
            in[1].of.i32 = 0;
            return e->api.wasmtime_func_call(ctx, &handler, in, 2, &out, 1, trap);
        });
    }
};
}

std::shared_ptr<WasmEngine> WasmEngine::load(const std::string& library, int limitMs, std::string& error) {
    auto e = std::make_shared<Engine>();
    if (!e->api.load(library, error)) { error = "Wasmtime could not be loaded: " + error; return nullptr; }
    e->limit = limitMs;
    auto* c = e->api.wasm_config_new();
    e->api.wasmtime_config_epoch_interruption_set(c, true);
    e->api.wasmtime_config_max_wasm_stack_set(c, 256 << 10);
    // Checks in the code instead of signals, so that nothing in the rest of Nib changes
    e->api.wasmtime_config_signals_based_traps_set(c, false);
    e->api.wasmtime_config_memory_reservation_set(c, 0);
    e->api.wasmtime_config_wasm_memory64_set(c, false);
    e->api.wasmtime_config_wasm_threads_set(c, false);
    e->engine = e->api.wasm_engine_new_with_config(c);
    if (!e->engine) { error = "Wasmtime does not work on this computer"; return nullptr; }
    e->watch = std::thread([p = e.get()] { p->run(); });
    return e;
}
std::unique_ptr<WasmPlugin> WasmPlugin::load(std::shared_ptr<WasmEngine> engine, const std::string& code, std::string& error) {
    auto p = std::make_unique<Plugin>();
    p->e = std::static_pointer_cast<Engine>(engine);
    if (!p->open(code, error)) return nullptr;
    return p;
}
#else
void stopWasmPlugin(const std::string&) {}
std::shared_ptr<WasmEngine> WasmEngine::load(const std::string&, int, std::string& error) { error = "this Nib was built without support for plugins from others"; return nullptr; }
std::unique_ptr<WasmPlugin> WasmPlugin::load(std::shared_ptr<WasmEngine>, const std::string&, std::string&) { return nullptr; }
#endif
