#ifndef RCM_PAYLOAD_H
#define RCM_PAYLOAD_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    RCM_PAYLOAD_FUSEE,
    RCM_PAYLOAD_HEKATE,
    RCM_PAYLOAD_TEGRAEXPLORER,
    RCM_PAYLOAD_GENERIC,
} rcm_payload_type_t;

rcm_payload_type_t rcm_payload_detect(const uint8_t *payload, size_t len);

uint8_t *rcm_payload_build(const uint8_t *user_payload, size_t user_len,
    size_t *out_len, char *err, size_t errlen);

#endif
