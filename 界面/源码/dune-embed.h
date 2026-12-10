#ifndef DUNE_EMBED_H
#define DUNE_EMBED_H

#include <stddef.h>

/* 由 dune.c 在 -DDUNE_EMBED 下提供。 */
int dune_embed_source(const char *source, size_t len, const char *base_dir,
                      char **error_out);
int dune_embed_file(const char *path, const char *base_dir,
                    char **error_out);

#endif
