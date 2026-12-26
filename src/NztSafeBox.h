#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void* user;
    void (*midi)(void* user, const char* name, const uint8_t* data, size_t len);
} nzt_py_sink;

enum { NZT_PY_OK = 0, NZT_PY_ERROR = 1, NZT_PY_TIMEOUT = 2, NZT_PY_BUSY = 3, NZT_PY_NOMEM = 4, NZT_PY_TOOBIG = 5 };

int nzt_py_run(const char* code, size_t len, size_t heapBytes, const nzt_py_sink* sink,
               char* msg, size_t msgLen, char* out, size_t outLen);
void nzt_py_stop(void);

#ifdef __cplusplus
}
#endif
