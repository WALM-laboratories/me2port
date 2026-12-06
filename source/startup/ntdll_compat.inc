/* Included in the thread adapter so Win32 and NT use the same guest objects. */
#include "compat_guest.h"

static void k_SetThreadPriority(CPU *c) {
    int32_t priority=(int32_t)ARG(1);
    if ((priority < -2 || priority > 2) && priority != -15 && priority != 15)
        return me2_win_fail(c,87); /* ERROR_INVALID_PARAMETER */
    pthread_mutex_lock(&g_kmx);
    GThread *thread=thread_of(ARG(0));
    if (thread) thread->base_priority=priority;
    pthread_mutex_unlock(&g_kmx);
    if (!thread) return me2_win_fail(c,ERROR_INVALID_HANDLE);
    RET(1);
}

static void k_GetThreadPriority(CPU *c) {
    pthread_mutex_lock(&g_kmx);
    GThread *thread=thread_of(ARG(0));
    int32_t priority=thread ? thread->base_priority : INT32_MAX;
    pthread_mutex_unlock(&g_kmx);
    if (!thread) hle_set_last_error(c,ERROR_INVALID_HANDLE);
    RET(priority);
}

static void nt_QueryInformationThread(CPU *c) {
    if (ARG(1) != 0) { /* ThreadBasicInformation is the supported class. */
        RET(0xc0000003u); /* STATUS_INVALID_INFO_CLASS */
        return;
    }

    uint32_t handle=ARG(0), out=ARG(2), bytes=ARG(3), length=ARG(4);
    uint32_t info[7]; /* x86 THREAD_BASIC_INFORMATION, seven 32-bit words. */
    if (bytes > sizeof info) bytes=sizeof info;
    pthread_mutex_lock(&g_kmx);
    KObj *object=handle==PSEUDO_THREAD ? NULL : ko_get(handle);
    GThread *thread=thread_of(handle);
    if (!thread) {
        RET(object ? 0xc0000024u : 0xc0000008u); /* OBJECT_TYPE_MISMATCH / INVALID_HANDLE */
        pthread_mutex_unlock(&g_kmx);
        return;
    }
    info[0]=thread_exit_status_locked(thread);
    info[1]=thread->teb;
    info[2]=rd32(c->fs_base+0x20); /* All guest threads belong to this process. */
    info[3]=thread->tid;
    info[4]=me2_process_affinity();
    int32_t base=thread->base_priority;
    /* No dynamic boosts: the runner models a normal-priority Win32 process. */
    info[5]=base == -15 ? 1 : base == 15 ? 15 : 8+base;
    info[6]=base;
    pthread_mutex_unlock(&g_kmx);

    /* The observed x86 ABI truncates to the caller's size and copies the
       result before writing the optional length. Neither write sets LastError. */
    if ((bytes && !me2_guest_write(out,info,bytes)) ||
        (length && !me2_guest_write(length,&bytes,sizeof bytes))) {
        RET(0xc0000005u); /* STATUS_ACCESS_VIOLATION */
        return;
    }
    RET(0);
}
