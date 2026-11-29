/* Shader RSX precompilati (generati da tools/gen_shaders.py durante la build PS3). */
#ifndef LAIKA_SHADERS_H
#define LAIKA_SHADERS_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    const unsigned char *data;
    unsigned size;
} shader_blob_t;

extern const shader_blob_t g_shader_blobs[];
extern const int g_shader_blob_count;

/* NULL se non c'è */
const shader_blob_t *shader_find(const char *name);

#ifdef __cplusplus
}
#endif

#endif
