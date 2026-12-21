/* Experimental data-only external frontend tables. */
#ifndef VTTS_EXTERNAL_TABLES_H
#define VTTS_EXTERNAL_TABLES_H
#include <stddef.h>
#include <stdint.h>
#include "vtts_text.h"
#ifdef __cplusplus
extern "C" {
#endif
extern const uint8_t *vtts_ext_payload;
/* Input must be 4-byte aligned, immutable and kept alive until unbind.
 * Binding a new pack clears the previous one even on failure. */
int vtts_ext_bind(vtts_lang lang, const void *data, size_t bytes);
void vtts_ext_unbind(void);
int vtts_ext_ready(vtts_lang lang);
#ifdef __cplusplus
}
#endif
#endif
