#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

void appendUtf8(std::string& out, uint32_t cp);
// Decodes the code point at i and advances i. Invalid bytes yield U+FFFD, one byte at a time.
uint32_t decodeUtf8(std::string_view s, size_t& i);
int cellWidth(uint32_t cp);                      // 0, 1 or 2 grid cells
size_t nextGrapheme(std::string_view s, size_t i);
size_t prevGrapheme(std::string_view s, size_t i);
int graphemeCells(std::string_view s, size_t start, size_t end);

int utf16Length(std::string_view s);             // UTF-16 units in s
size_t byteFromUtf16(std::string_view s, int u16);

// Column mapping between byte offsets and grid cells, expanding tabs.
int visualColumn(std::string_view line, size_t byte, int tab, size_t from = 0, int col = 0);  // col: where `from` is
size_t byteFromVisual(std::string_view line, double cell, int tab, size_t from = 0, int col = 0);  // nearest boundary

bool isWordByte(unsigned char c);                // letters, digits, _, any non-ASCII
std::string lower(std::string_view s);           // ASCII only
std::string trim(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);
bool startsWith(std::string_view s, std::string_view p);
bool endsWith(std::string_view s, std::string_view p);

// Fuzzy subsequence match. Returns false when pattern does not match.
bool fuzzyMatch(std::string_view pattern, std::string_view text, int& score, std::vector<int>* hits = nullptr);
