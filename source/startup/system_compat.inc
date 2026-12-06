/* Host and guest system queries for the adapted hle_exe.c. */
#include "compat_guest.h"

extern uint32_t me2_drive_mask(void);
static void k__getdrives(CPU *c) { RET(me2_drive_mask()); }

static void k_Netbios(CPU *c) {
    uint32_t ncb=ARG(0);
    if (!me2_guest_span(ncb,64)) { RET(0x07); return; } /* NRC_BADDR */
    uint8_t cmd=rd8(ncb), status;
    if (cmd==0x37) { /* NCBENUM: LANA_ENUM for a machine with no NetBIOS transport */
        uint32_t buf=rd32(ncb+4);
        if (rd16(ncb+8)<256) status=1; /* NRC_BUFLEN: length and 255 LANA numbers */
        else if (!me2_guest_span(buf,256)) status=7;
        else { memset(M+buf,0,256); status=0; }
    } else if (cmd&0x80) status=3; /* NRC_ILLCMD: no async NetBIOS service */
    else status=0x3f; /* NRC_OPENERR: no adapter for synchronous operations */
    wr8(ncb+1,status); wr8(ncb+49,status); RET(status);
}

static void k_ReportFault(CPU *c) {
    uint32_t xp=ARG(0), pair[2], record[20];
    uint32_t error=0;
    if (ARG(1) || !xp) error=87;
    else if (!me2_guest_read(pair,xp,sizeof pair) || !me2_guest_read(record,pair[0],sizeof record) ||
             !me2_guest_access(pair[1],716,0)) error=998;
    if (error) {
        hle_set_last_error(c,error); RET(3); return; /* frrvErr */
    }
    fprintf(stderr,"[hle] ReportFault: guest exception %08x; no Windows error reporter\n",record[0]);
    RET(4); /* frrvErrNoDW: no report was submitted */
}

/* WinInet distinguishes configured connectivity from reachability. Look for
 * a usable default route without sending traffic or consulting DNS. */
static int me2_has_default_route(void) {
    char line[512], dev[64];
    FILE *f=fopen("/proc/net/route","r");
    if (f) {
        while (fgets(line,sizeof line,f)) {
            unsigned dest, flags, mask;
            if (sscanf(line,"%63s %x %*x %x %*u %*u %*u %x",dev,&dest,&flags,&mask)==4 &&
                !dest && !mask && (flags&1) && !(flags&0x200) && strcmp(dev,"lo")) {
                fclose(f); return 1;
            }
        }
        fclose(f);
    }
    f=fopen("/proc/net/ipv6_route","r");
    if (f) {
        while (fgets(line,sizeof line,f)) {
            unsigned prefix, src_prefix, flags;
            if (sscanf(line,"%*32s %x %*32s %x %*32s %*x %*x %*x %x %63s",
                       &prefix,&src_prefix,&flags,dev)==4 &&
                !prefix && !src_prefix && (flags&1) && !(flags&0x200) && strcmp(dev,"lo")) {
                fclose(f); return 1;
            }
        }
        fclose(f);
    }
    return 0;
}
static void k_InternetGetConnectedState(CPU *c) {
    uint32_t flags=ARG(0);
    if (ARG(1) || !me2_optional_span(flags,4)) return me2_win_fail(c,87);
    int connected=me2_has_default_route();
    if (flags) wr32(flags,connected ? 2 : 0x20); /* LAN or OFFLINE */
    RET(connected);
}
