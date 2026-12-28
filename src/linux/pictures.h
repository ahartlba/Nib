#pragma once
#include "../ui/app.h"

// Decodes a picture, or draws an SVG, into premultiplied pixels. For background threads.
void readPicture(const PictureRequest& q, LoadedPicture& p, std::vector<uint32_t>& px, int& w, int& h);
// The first picture in a file, no larger than most on any side.
bool readThumbnail(const std::string& path, double most, std::vector<uint32_t>& px, int& w, int& h);
bool writePng(const std::string& path, std::vector<uint32_t>& px, int w, int h);
