#include "hle.h"
#include <stdbool.h>

typedef struct { Module *module; uint32_t root, size; } ResourceTree;

static bool span(uint32_t size, uint32_t off, uint32_t n) {
    return off <= size && n <= size - off;
}

static bool tree_for(Module *m, ResourceTree *out) {
    if (!m || m->size < 64 || rd16(m->base) != 0x5a4d) return false;
    uint32_t pe=rd32(m->base+0x3c);
    if (!span(m->size,pe,24) || rd32(m->base+pe)!=0x4550) return false;
    uint32_t opt=pe+24, len=rd16(m->base+pe+20);
    if (len<120 || !span(m->size,opt,len) || rd16(m->base+opt)!=0x10b || rd32(m->base+opt+92)<3)
        return false;
    uint32_t rva=rd32(m->base+opt+112), size=rd32(m->base+opt+116);
    if (!rva || size<16 || !span(m->size,rva,size)) return false;
    *out=(ResourceTree){m,m->base+rva,size};
    return true;
}

static bool module_tree(uint32_t module, ResourceTree *out) {
    if (!module) module=hle_module_handle("MassEffect2.exe");
    Module *m=module ? rt_module_at(module) : NULL;
    return m && module==m->base && tree_for(m,out);
}

static bool entries(ResourceTree t, uint32_t dir, uint32_t *first, uint32_t *count) {
    if (!span(t.size,dir,16)) return false;
    uint32_t n=rd16(t.root+dir+12)+rd16(t.root+dir+14);
    if (!span(t.size,dir+16,8*n)) return false;
    *first=t.root+dir+16;
    *count=n;
    return true;
}

static bool numeric_directory(ResourceTree t, uint32_t dir, uint32_t id, uint32_t *next) {
    uint32_t e,n;
    if (id>0xffff || !entries(t,dir,&e,&n)) return false;
    for (uint32_t i=0;i<n;++i,e+=8) if (rd32(e)==id) {
        uint32_t target=rd32(e+4);
        if (!(target&0x80000000u)) return false;
        *next=target&0x7fffffffu;
        return true;
    }
    return false;
}

static bool payload(ResourceTree t, uint32_t handle, uint32_t *addr, uint32_t *size) {
    if (handle<t.root || (handle-t.root)%4 || !span(t.size,handle-t.root,16)) return false;
    uint32_t rva=rd32(handle), n=rd32(handle+4);
    if (!rva || rva>=t.module->size || !span(t.module->size,rva,n)) return false;
    *addr=t.module->base+rva; *size=n;
    return true;
}

void me2_FindResourceW(CPU *c) {
    ResourceTree t;
    uint32_t type,name,e,n,chosen=0,rank=0;
    uint32_t error=1812; /* ERROR_RESOURCE_DATA_NOT_FOUND */
    if (!module_tree(ARG(0),&t)) goto miss;
    error=1813;
    if (!numeric_directory(t,0,ARG(2),&type)) goto miss;
    error=1814;
    if (!numeric_directory(t,type,ARG(1),&name)) goto miss;
    error=1815;
    if (!entries(t,name,&e,&n)) goto miss;
    for (uint32_t i=0;i<n;++i,e+=8) {
        uint32_t lang=rd32(e), off=rd32(e+4), addr,size;
        if (lang>0xffff || off&0x80000000u || !span(t.size,off,16) ||
            !payload(t,t.root+off,&addr,&size)) continue;
        /* Minimal locale fallback for the bootstrap: neutral, en-US, then first. */
        unsigned priority=lang==0 ? 3 : lang==1033 ? 2 : 1;
        if (priority>rank) { chosen=t.root+off; rank=priority; }
    }
    if (chosen) { RET(chosen); return; }
miss:
    hle_set_last_error(c,error); RET(0);
}

void me2_LoadResource(CPU *c) {
    ResourceTree t; uint32_t ptr,size,handle=ARG(1);
    if (module_tree(ARG(0),&t) && payload(t,handle,&ptr,&size)) { RET(handle); return; }
    hle_set_last_error(c,1812); RET(0);
}

void me2_SizeofResource(CPU *c) {
    ResourceTree t; uint32_t ptr,size;
    if (module_tree(ARG(0),&t) && payload(t,ARG(1),&ptr,&size)) { RET(size); return; }
    hle_set_last_error(c,1812); RET(0);
}

void me2_LockResource(CPU *c) {
    ResourceTree t; uint32_t handle=ARG(0),ptr,size;
    if (handle && tree_for(rt_module_at(handle),&t) && payload(t,handle,&ptr,&size)) { RET(ptr); return; }
    RET(0);
}
