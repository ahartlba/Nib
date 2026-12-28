#pragma once
#include <memory>
#include <string>
#include "../../sdk/nib_plugin.h"

// Runs plugins from others. Each is a WebAssembly file that can only reach its own memory and the functions in
// sdk/nib_plugin.h. Wasmtime, which does the work, is a library that is loaded when the first such plugin starts.
class WasmEngine {
public:
    static std::shared_ptr<WasmEngine> load(const std::string& library, int limitMs, std::string& error);  // null if it cannot be loaded
    virtual ~WasmEngine() = default;
    virtual void interrupt() = 0;  // ends the call that is running, and all later ones. From any thread
};
// All of it on the thread the plugin runs on
class WasmPlugin {
public:
    static std::unique_ptr<WasmPlugin> load(std::shared_ptr<WasmEngine> engine, const std::string& code, std::string& error);
    virtual ~WasmPlugin() = default;
    virtual bool event(const NibEvent& e, std::string& error) = 0;  // false: it broke a rule and must not be called again
};
// For the functions a plugin calls: ends the plugin once the function is back, and says why.
void stopWasmPlugin(const std::string& why);
