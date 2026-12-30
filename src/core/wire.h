#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "json.h"

// What Nib and its helper on another computer send each other: a line of JSON and any bytes that belong to it.
//
// To the helper: "op" says what to do, and "id" is there if an answer is expected. From the helper: "re" is the id of what it
// answers, or "ev" names something that happened. "of" is the program or shell a message is about.
constexpr const char* kWireHello = "NIB-HELPER 1\n";  // before the first message; another number is another language
struct Frame {
    Json head;
    std::string data;
};
std::string packFrame(const Json& head, std::string_view data = {});
class FrameReader {
public:
    bool feed(const char* p, size_t n, std::vector<Frame>& out);  // false if this is no message at all
private:
    std::string buffer_;
};
