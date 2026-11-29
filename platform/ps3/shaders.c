#include "shaders.h"
#include <string.h>

#ifndef H64_PS3
/* build di prova su PC: nessuno shader RSX */
const shader_blob_t g_shader_blobs[1] = { { "", 0, 0 } };
const int g_shader_blob_count = 0;
#endif

const shader_blob_t *shader_find(const char *name)
{
    for (int i = 0; i < g_shader_blob_count; i++)
        if (!strcmp(g_shader_blobs[i].name, name)) return &g_shader_blobs[i];
    return 0;
}
