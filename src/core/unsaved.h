#pragma once
#include <memory>
#include <string>
#include <vector>
#include "document.h"
#include "json.h"

// Changes that are not saved yet, written beside the session so that they survive when Nib ends without being asked to.
// Every window has a folder of its own and keeps it locked. A folder nobody holds was left by a window that is gone.
class Unsaved {
public:
    struct Item {
        std::string path, untitled, lang;     // untitled: the name of a file that was never saved
        std::string text;                     // as the file would be written
        long long modified = 0, size = 0;     // of the file the changes were made to
        Pos at;
        bool notebook = false, front = false;
    };
    struct Left { std::vector<Item> items; Json session; std::string given_up; };  // given_up: a folder that ended Nib each time

    explicit Unsaved(const std::string& stateDir);
    ~Unsaved();  // leaves everything as it is, like a crash
    Unsaved(const Unsaved&) = delete;
    Unsaved& operator=(const Unsaved&) = delete;

    Left take();       // what other windows left. It stays on disk until taken()
    void taken();      // it is safe here
    void put(int id, Item item);  // written by a thread, the latest wins
    void drop(int id);
    void session(std::string json);
    void flush();
    void finish();     // everything was saved or given up
    const std::string& folder() const { return folder_; }

private:
    struct Writer;
    std::string all_, folder_;
    std::shared_ptr<void> lock_;
    std::vector<std::pair<std::string, std::shared_ptr<void>>> left_;
    std::unique_ptr<Writer> writer_;
};
