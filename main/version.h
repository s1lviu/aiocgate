#pragma once
#include <stdint.h>

// Accept M.m.p and M.m.p-beta.n, each component limited to three digits.
static inline int64_t release_code(const char *text)
{
    int64_t value=0;
    for (int i=0;i<4;i++) {
        unsigned v=0,n=0;
        while (*text>='0' && *text<='9') {
            if (++n>3) return -1;
            v=v*10+(*text++-'0');
        }
        if (!n) return -1;
        value=value*1001+v;
        if (i<2 && *text++!='.') return -1;
        if (i==2) {
            if (!*text) return value*1001+1000;
            const char *suffix="-beta.";
            while (*suffix) if (*text++!=*suffix++) return -1;
        }
    }
    return *text?-1:value;
}
