// Small helpers for the plugins that come with Nib. They use no library, so that they build for WebAssembly as well.
#pragma once
#include "../../sdk/nib_plugin.h"
#define LEN(a) ((int)(sizeof(a) / sizeof *(a)))
#define SAY(s, error) nib_toast(s, sizeof(s) - 1, error)
static inline int isWord(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static inline int same(const char* a, const char* b, uint32_t n) { for (uint32_t i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
static inline void copy(char* to, const char* from, uint32_t n) { for (uint32_t i = 0; i < n; i++) to[i] = from[i]; }
static inline uint32_t putNumber(char* out, int32_t n) {
    char d[12];
    int k = 0;
    do d[k++] = (char)('0' + n % 10); while (n /= 10);
    for (int i = 0; i < k; i++) out[i] = d[k - 1 - i];
    return (uint32_t)k;
}
// Cuts text to at most this size, not inside of a letter.
static inline uint32_t cut(const char* s, uint32_t n, uint32_t most) { if (n <= most) return n; while (most && ((unsigned char)s[most] & 0xC0) == 0x80) most--; return most; }
