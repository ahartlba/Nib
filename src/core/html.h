#pragma once
#include <optional>
#include <string>

// The little that Nib reads of HTML, which outputs of notebooks come as. It does not draw it.

struct HtmlVideo {
    std::string type;    // such as video/mp4, may be missing
    std::string base64;  // the video itself, or else
    std::string source;  // where it is: a path or an address
    float w = 0, h = 0;  // as wished, 0 where nothing is said
    bool loop = false, starts = false;
};
std::optional<HtmlVideo> videoIn(const std::string& html);  // the first one
std::string withoutTags(const std::string& html);           // the text, without scripts and styles
bool isStandIn(const std::string& text);                    // <IPython.core.display.HTML object>, where a text should be
bool needsBrowser(const std::string& html, const std::string& text);  // the text that came with it does not say what it shows
std::string fileAddress(const std::string& path);           // file:///…
std::string browserPage(const std::string& html, const std::string& title, const std::string& folder);  // folder: what other files are looked for in, or ""
