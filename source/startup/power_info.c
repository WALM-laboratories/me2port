#define _GNU_SOURCE
#include "hle.h"
#include <sched.h>
#include <stdio.h>
#include <unistd.h>

enum { PROCESSOR_INFORMATION=11, RECORD_BYTES=24, MAX_PROCESSORS=32 };

int me2_cpu_count(void) {
    cpu_set_t set;
    long count=sched_getaffinity(0,sizeof(set),&set)==0 ? CPU_COUNT(&set) : 0;
    if (count<1) count=sysconf(_SC_NPROCESSORS_ONLN);
    return count<1 ? 1 : count>MAX_PROCESSORS ? MAX_PROCESSORS : (int)count;
}

static uint32_t mhz(int cpu, const char *field) {
    char path[128];
    snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/cpufreq/%s",cpu,field);
    FILE *f=fopen(path,"r");
    if (!f) return 0;
    unsigned long khz=0;
    if (fscanf(f,"%lu",&khz)!=1 || khz/1000>UINT32_MAX) khz=0;
    fclose(f);
    return (uint32_t)(khz/1000);
}

void me2_CallNtPowerInformation(CPU *c) {
    if (ARG(0)!=PROCESSOR_INFORMATION) { RET(0xc00000bbu); return; } /* STATUS_NOT_SUPPORTED */
    uint32_t out=ARG(3), len=ARG(4);
    int count=me2_cpu_count();
    uint32_t required=(uint32_t)count*RECORD_BYTES;
    if (ARG(1) || ARG(2) || !out || (uint64_t)out+required>UINT64_C(0x100000000)) {
        RET(0xc000000du); return; /* STATUS_INVALID_PARAMETER */
    }
    if (len<required) { RET(0xc0000023u); return; } /* STATUS_BUFFER_TOO_SMALL */

    cpu_set_t set;
    int have_set=sched_getaffinity(0,sizeof(set),&set)==0 && CPU_COUNT(&set)>0;
    for (int i=0,cpu=0; i<count; ++i,++cpu,out+=RECORD_BYTES) {
        if (have_set) while (cpu<CPU_SETSIZE && !CPU_ISSET(cpu,&set)) ++cpu;
        uint32_t max=mhz(cpu,"cpuinfo_max_freq"), current=mhz(cpu,"scaling_cur_freq");
        uint32_t limit=mhz(cpu,"scaling_max_freq");
        if (!max) max=limit;
        if (!limit) limit=max;
        wr32(out,(uint32_t)i);
        wr32(out+4,max);
        wr32(out+8,current);
        wr32(out+12,limit);
        wr32(out+16,0); /* no Windows idle-state mapping */
        wr32(out+20,0);
    }
    RET(0);
}
