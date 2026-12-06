"""Build-local adaptation of the reference D3D9 handler and presenters."""
from pathlib import Path
import sys

source, target = map(Path, sys.argv[1:])
text = source.read_text()
if source.name == 'hle_d3d9_gl.h':
    anchor = 'glog("eglSwapBuffers failed: 0x%x\\n", p_eglGetError()); }'
    frame = 'Img im; if (!img_of(C, bb, &im) || im.g->kind != 1) return;'
    if text.count(anchor) != 1 or text.count(frame) != 1:
        raise SystemExit('reference EGL presentation path changed; update adaptation')
    text = text.replace(frame, frame + '''
    void *me2_drawable = g_presenter && g_ws_kind && g_winbit && !g_cpupresent && !g_fakew
                         ? me2_window_take_for_present() : NULL;
    if (me2_drawable) {
        extern void me1gl_set_window(void *);
        me1gl_set_window(me2_drawable);
    }''')
    target.write_text(text.replace(anchor, anchor + '\n'
                      '            else if (!fake) startup_first_present();'))
    sys.exit(0)
if source.name == 'hle_d3d9_vk.h':
    anchor = 'VkResult pr = subopt_test(vkQueuePresentKHR(VQ, &pi));'
    frame = 'vwin_apply();\n    Att a; if (!att_of(bb, &a) || a.r->kind != 1) return;'
    if text.count(anchor) != 1 or text.count(frame) != 1:
        raise SystemExit('reference Vulkan presentation path changed; update adaptation')
    text = text.replace(frame, '''Att a; if (!att_of(bb, &a) || a.r->kind != 1) return;
    void *me2_drawable = VX.ws && VX.swapext && vkCreateWsSurface && !VW.cpu && !VW.fake
                         ? me2_window_take_for_present() : NULL;
    if (me2_drawable) {
        pthread_mutex_lock(&g_pmx);
        g_win_pending = me2_drawable;
        g_win_gen++;
        pthread_mutex_unlock(&g_pmx);
    }
    vwin_apply();''')
    target.write_text(text.replace(anchor, '''VkResult window_result = vkQueuePresentKHR(VQ, &pi);
        if (VW.win && !VW.fake && (window_result == VK_SUCCESS || window_result == VK_SUBOPTIMAL_KHR)) startup_first_present();
        VkResult pr = subopt_test(window_result);'''))
    sys.exit(0)
anchor = 'static uint32_t f_Direct3DCreate9(CPU* c) {\n'
exports = '#define L_FN(X) X("d3d9.dll", Direct3DCreate9, 1, f_Direct3DCreate9)'
table = 'const HleDef hle_d3d9_defs[] = { ALL(DEF) L_FN(FDEF) L_DXF(FDEF) };'
if any(text.count(s) != 1 for s in (anchor, exports, table)):
    raise SystemExit('reference D3D9 handler or export table changed; update adaptation')
text = text.replace(anchor, '''/* Version handshake only; shader and utility exports are independent. */
static uint32_t me2_D3DXCheckVersion(CPU* c) { return A(0) == 32 && A(1) == 39; }

''' + anchor + '    startup_d3d9();\n')
text = text.replace(exports, exports + ' X("d3dx9_39.dll", D3DXCheckVersion, 2, me2_D3DXCheckVersion)')
# This D3DX10 math export has the same guest ABI as the donor D3DX9 export.
text = text.replace(table, table.replace('L_DXF(FDEF) };', '''L_DXF(FDEF)
    FDEF("d3dx10_39.dll", D3DXMatrixInverse, 3, x_D3DXMatrixInverse)
};'''))
target.write_text('#include "events.h"\n#include "native_window.h"\n' + text)
