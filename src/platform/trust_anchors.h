/* Gomulu kok sertifika listesi (tools/gen_trust_anchors.py tarafindan uretilir). */
#ifndef RASAT_TRUST_ANCHORS_H
#define RASAT_TRUST_ANCHORS_H

#include <stddef.h>
#include <bearssl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const br_x509_trust_anchor rasat_trust_anchors[];
extern const size_t rasat_trust_anchors_num;

#ifdef __cplusplus
}
#endif

#endif /* RASAT_TRUST_ANCHORS_H */
