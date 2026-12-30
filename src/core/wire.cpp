#include "wire.h"
#include <cstdint>

static void number(std::string& s, uint32_t n) { for (int i = 0; i < 4; i++) s += (char)(n >> i * 8 & 255); }
static uint32_t number(const char* p) { uint32_t n = 0; for (int i = 0; i < 4; i++) n |= (uint32_t)(unsigned char)p[i] << i * 8; return n; }

std::string packFrame(const Json& head, std::string_view data) {
    std::string h = head.dump(), s;
    s.reserve(8 + h.size() + data.size());
    number(s, (uint32_t)h.size());
    number(s, (uint32_t)data.size());
    s += h;
    s += data;
    return s;
}
bool FrameReader::feed(const char* p, size_t n, std::vector<Frame>& out) {
    buffer_.append(p, n);
    size_t at = 0;
    while (buffer_.size() - at >= 8) {
        const size_t h = number(buffer_.data() + at), d = number(buffer_.data() + at + 4);
        if (h > 256u << 20 || d > 1100u << 20) return false;
        if (buffer_.size() - at < 8 + h + d) { buffer_.reserve(at + 8 + h + d); break; }
        std::string error;
        Json j = Json::parse(std::string_view(buffer_).substr(at + 8, h), &error);
        if (!j.isObject()) return false;
        out.push_back({std::move(j), buffer_.substr(at + 8 + h, d)});
        at += 8 + h + d;
    }
    buffer_.erase(0, at);
    return true;
}
