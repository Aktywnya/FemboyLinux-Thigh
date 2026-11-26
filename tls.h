#ifndef THIGH_TLS_H
#define THIGH_TLS_H

#include <stddef.h>

/* Raw HTTP response (headers + body) fetched over TLS. Caller parses it. */
void *https_get_raw(const char *host, const char *port, const char *path,
                    size_t *out_len, char **err);

#endif
