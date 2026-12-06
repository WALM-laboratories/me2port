#include "status.h"
#include <stdio.h>

static void counter(char out[32], unsigned done, unsigned total) {
    if (total) snprintf(out,32,"%u / %u",done,total);
    else if (done) snprintf(out,32,"%u",done);
    else snprintf(out,32,"ожидание");
}

void loading_status_format(char *out, size_t capacity, const LoadingStatus *s) {
    char files[32], libraries[32];
    counter(files,s->files,s->file_total);
    counter(libraries,s->libraries,s->library_total);
    char shaders[128];
    if (s->shaders_unknown) snprintf(shaders,sizeof(shaders),"Шейдеры: ожидание");
    else snprintf(shaders,sizeof(shaders),"Шейдеры: %u\nHLSL: %u · кэш: %u",s->shaders,s->compiled,s->cached);
    snprintf(out,capacity,"Готовность запуска: %s\nФайлы: %s\nБиблиотеки: %s\n%s%s%s",s->phase,files,libraries,
             shaders,s->failure ? "\n" : "",s->failure ? s->failure : "");
}
