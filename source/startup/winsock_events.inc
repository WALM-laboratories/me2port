/* Local Win32 event objects, independent of host networking. */
static void wsa_create_event(CPU* c) {
    obj_create(c, KO_EVENT, 0, 0, 1, 0, 0);
}

static void wsa_close_event(CPU* c) {
    pthread_mutex_lock(&g_kmx);
    KObj* o = get_typed(c, ARG(0), KO_EVENT);
    if (o) ko_release(o);
    pthread_mutex_unlock(&g_kmx);
    RET(o != NULL);
}

static void wsa_wait_events(CPU* c) {
    uint32_t n = ARG(0), p = ARG(1), hs[64];
    if (!n || n > 64 || !p || (uint64_t)p + 4u * n > (UINT64_C(1) << 32)) {
        hle_set_last_error(c, ERROR_INVALID_PARAMETER);
        RET(WAIT_FAILED); return;
    }
    if (ARG(4)) { /* no queued APC / completion routines in this runtime */
        hle_set_last_error(c, 10045 /* WSAEOPNOTSUPP */);
        RET(WAIT_FAILED); return;
    }
    for (uint32_t i = 0; i < n; ++i) hs[i] = rd32(p + 4u * i);
    RET(wait_objects(c, n, hs, ARG(2) != 0, ARG(3), 1));
}
