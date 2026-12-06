/* Virtual input contexts; the frontend delivers composed text as WM_CHAR,
 * so this shim owns associations but has no IME composition to report. */
static struct { uint32_t handle, tid; } me2_imc[128];
static uint32_t me2_next_imc = 0x0c300000;

static int me2_find_imc(CPU* c, uint32_t h) {
    uint32_t tid = rd32(c->fs_base + 0x24);
    for (unsigned i = 0; h && i < sizeof me2_imc / sizeof *me2_imc; ++i)
        if (me2_imc[i].handle == h && me2_imc[i].tid == tid) return i;
    return -1;
}

static void im_ImmCreateContext(CPU* c) {
    for (unsigned i = 0; i < sizeof me2_imc / sizeof *me2_imc; ++i) {
        if (!me2_imc[i].handle && me2_next_imc != UINT32_MAX) {
            me2_imc[i].handle = ++me2_next_imc;
            me2_imc[i].tid = rd32(c->fs_base + 0x24);
            RET(me2_imc[i].handle); return;
        }
    }
    SETERR(8); RET(0);
}

static void im_ImmDestroyContext(CPU* c) {
    uint32_t h = ARG(0);
    int i = me2_find_imc(c, h);
    if (i < 0) { SETERR(6); RET(0); return; }
    me2_imc[i].handle = 0;
    pthread_mutex_lock(&g_wmx);
    for (unsigned j = 0; j < WIN_MAX; ++j)
        if (g_win[j].used && g_win[j].imc == h) g_win[j].imc = g_win[j].imc_borrows = 0;
    pthread_mutex_unlock(&g_wmx);
    RET(1);
}

static void im_ImmAssociateContext(CPU* c) {
    uint32_t h = ARG(1), old = 0;
    if (h && me2_find_imc(c, h) < 0) { SETERR(6); RET(0); return; }
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(ARG(0));
    if (!w) SETERR(1400);
    else if (w->tid != rd32(c->fs_base + 0x24)) SETERR(5);
    else {
        old = w->imc;
        if (old != h) w->imc_borrows = 0;
        w->imc = h;
    }
    pthread_mutex_unlock(&g_wmx);
    RET(old);
}

static void im_ImmGetContext(CPU* c) {
    uint32_t h = 0;
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(ARG(0));
    if (w && me2_find_imc(c, w->imc) >= 0 && w->imc_borrows != UINT32_MAX) {
        h = w->imc;
        ++w->imc_borrows;
    }
    pthread_mutex_unlock(&g_wmx);
    RET(h);
}

static void im_ImmReleaseContext(CPU* c) {
    pthread_mutex_lock(&g_wmx);
    Win* w = win_get(ARG(0));
    int ok = w && w->imc == ARG(1) && w->imc_borrows && me2_find_imc(c, ARG(1)) >= 0;
    if (ok) --w->imc_borrows;
    pthread_mutex_unlock(&g_wmx);
    RET(ok);
}

static void im_ImmGetCompositionStringW(CPU* c) {
    RET(me2_find_imc(c, ARG(0)) >= 0 ? (uint32_t)-1 : (uint32_t)-2);
}
