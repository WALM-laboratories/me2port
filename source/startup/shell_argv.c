#include "hle.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static bool separator(uint16_t c) { return c==' ' || c=='\t'; }

/* argv[0] follows the Shell32 executable-name rule. Later arguments use
   backslash parity before quotes; triples of consecutive quotes emit a quote. */
static unsigned parse(const uint16_t *p, uint32_t table, uint32_t text) {
    unsigned argc=1;
    wr32(table,text);
    if (*p=='"') {
        while (*++p && *p!='"') { wr16(text,*p); text+=2; }
        if (*p) ++p;
    } else {
        while (*p && !separator(*p)) { wr16(text,*p++); text+=2; }
    }
    wr16(text,0); text+=2;
    while (separator(*p)) ++p;
    while (*p) {
        wr32(table+4*argc++,text);
        unsigned quotes=0;
        while (*p && (quotes || !separator(*p))) {
            unsigned slashes=0;
            while (*p=='\\') { ++slashes; ++p; }
            unsigned copies=*p=='"' ? slashes/2 : slashes;
            while (copies--) { wr16(text,'\\'); text+=2; }
            if (*p=='"') {
                if (slashes&1) { wr16(text,'"'); text+=2; }
                else ++quotes;
                ++p;
                while (*p=='"') {
                    if (++quotes==3) { wr16(text,'"'); text+=2; quotes=0; }
                    ++p;
                }
                if (quotes==2) quotes=0;
            } else if (*p && (quotes || !separator(*p))) {
                wr16(text,*p++); text+=2;
            }
        }
        wr16(text,0); text+=2;
        while (separator(*p)) ++p;
    }
    wr32(table+4*argc,0);
    return argc;
}

void me2_CommandLineToArgvW(CPU *c) {
    uint32_t line=ARG(0), count=ARG(1);
    if (!line || !count || count>UINT32_MAX-3) {
        hle_set_last_error(c,87); RET(0); return;
    }
    unsigned n=0;
    for (; n<32767 && (uint64_t)line+2*n+1<=UINT32_MAX; ++n)
        if (!rd16(line+2*n)) break;
    if (n==32767 || (uint64_t)line+2*n+1>UINT32_MAX) {
        hle_set_last_error(c,87); RET(0); return;
    }
    const char *exe=n ? NULL : hle_module_path(0);
    if (exe) n=(unsigned)strlen(exe);
    uint16_t *copy=malloc((n+1)*sizeof(*copy));
    uint32_t table=copy ? ghalloc((n+2)*6,0) : 0;
    if (!table) {
        free(copy); hle_set_last_error(c,8); RET(0); return;
    }
    uint32_t text=table+(n+2)*4;
    if (exe) {
        /* Empty input returns the executable path as a single argument,
           even when the path itself contains whitespace. */
        wr32(table,text); wr32(table+4,0);
        for (unsigned i=0;i<=n;i++) wr16(text+2*i,(unsigned char)exe[i]);
        wr32(count,1);
    } else {
        for (unsigned i=0;i<=n;i++) copy[i]=rd16(line+2*i);
        wr32(count,parse(copy,table,text));
    }
    free(copy);
    RET(table);
}
