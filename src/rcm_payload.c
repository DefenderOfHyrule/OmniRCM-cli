#include "rcm_payload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t INTERMEZZO[] = {
    0x5C, 0x00, 0x9F, 0xE5, 0x5C, 0x10, 0x9F, 0xE5, 0x5C, 0x20, 0x9F, 0xE5, 0x01, 0x20, 0x42, 0xE0,
    0x0E, 0x00, 0x00, 0xEB, 0x48, 0x00, 0x9F, 0xE5, 0x10, 0xFF, 0x2F, 0xE1, 0x00, 0x00, 0xA0, 0xE1,
    0x48, 0x00, 0x9F, 0xE5, 0x48, 0x10, 0x9F, 0xE5, 0x01, 0x29, 0xA0, 0xE3, 0x07, 0x00, 0x00, 0xEB,
    0x38, 0x00, 0x9F, 0xE5, 0x01, 0x19, 0xA0, 0xE3, 0x01, 0x00, 0x80, 0xE0, 0x34, 0x10, 0x9F, 0xE5,
    0x03, 0x28, 0xA0, 0xE3, 0x01, 0x00, 0x00, 0xEB, 0x20, 0x00, 0x9F, 0xE5, 0x10, 0xFF, 0x2F, 0xE1,
    0x04, 0x30, 0x91, 0xE4, 0x04, 0x30, 0x80, 0xE4, 0x04, 0x20, 0x52, 0xE2, 0xFB, 0xFF, 0xFF, 0x1A,
    0x1E, 0xFF, 0x2F, 0xE1,
    0x00, 0xF0, 0x00, 0x40,
    0x20, 0x00, 0x01, 0x40,
    0x7C, 0x00, 0x01, 0x40,
    0x00, 0x00, 0x01, 0x40,
    0x40, 0x0E, 0x01, 0x40,
    0x00, 0x70, 0x01, 0x40,
};

static const uint8_t SPREAD_PATTERN[4] = { 0x00, 0x00, 0x01, 0x40 };

#define MAX_PAYLOAD_SIZE 0x1ED58
#define MAX_TOTAL_SIZE   0x30298
#define PACKET_SIZE      0x1000

rcm_payload_type_t rcm_payload_detect(const uint8_t *payload, size_t len)
{
    if (len < 5) return RCM_PAYLOAD_GENERIC;

    if (payload[0] == 0xDF && payload[1] == 0xF0 &&
        payload[2] == 0x2F && payload[3] == 0xE3)
        return RCM_PAYLOAD_FUSEE;

    if (payload[0] == 0x08 && payload[1] == 0x00 &&
        payload[2] == 0x4F && payload[3] == 0xE2) {
        static const char switchbrew[] = "switchbrew";
        size_t hekate_len = len < 0x500 ? len : 0x500;
        size_t needle_len = sizeof(switchbrew) - 1;
        if (hekate_len >= needle_len) {
            for (size_t i = 0; i <= hekate_len - needle_len; i++) {
                if (memcmp(payload + i, switchbrew, needle_len) == 0)
                    return RCM_PAYLOAD_HEKATE;
            }
        }
    }

    static const char te_println[] = "println";
    size_t needle_len = sizeof(te_println) - 1;
    if (len >= needle_len) {
        for (size_t i = 0; i <= len - needle_len; i++) {
            if (memcmp(payload + i, te_println, needle_len) == 0)
                return RCM_PAYLOAD_TEGRAEXPLORER;
        }
    }

    return RCM_PAYLOAD_GENERIC;
}

uint8_t *rcm_payload_build(const uint8_t *user_payload, size_t user_len,
    size_t *out_len, char *err, size_t errlen)
{
    if (err && errlen) err[0] = '\0';

    if (user_len > MAX_PAYLOAD_SIZE) {
        if (err) snprintf(err, errlen, "Payload too large: %zu bytes (max %d)", user_len, MAX_PAYLOAD_SIZE);
        return NULL;
    }
    if (user_len < 0x4000) {
        if (err) snprintf(err, errlen, "Payload too small: %zu bytes (min %d)", user_len, 0x4000);
        return NULL;
    }

    size_t total_size = 0x10E8 + user_len + 0x21C0;
    total_size += PACKET_SIZE - (total_size % PACKET_SIZE);
    if ((total_size / PACKET_SIZE % 2) == 0)
        total_size += PACKET_SIZE;

    if (total_size > MAX_TOTAL_SIZE) {
        if (err) snprintf(err, errlen, "Computed buffer too large: 0x%zx (max 0x%x)", total_size, MAX_TOTAL_SIZE);
        return NULL;
    }

    uint8_t *payload = calloc(1, total_size);
    if (!payload) {
        if (err) snprintf(err, errlen, "out of memory");
        return NULL;
    }

    payload[0] = 0x98;
    payload[1] = 0x02;
    payload[2] = 0x03;

    memcpy(payload + 0x2A8, INTERMEZZO, sizeof(INTERMEZZO));

    memcpy(payload + 0x10E8, user_payload, 0x4000);

    for (int i = 0; i < 0x870; i++)
        memcpy(payload + 0x50E8 + i * 4, SPREAD_PATTERN, 4);

    size_t remaining = user_len - 0x4000;
    if (remaining > 0)
        memcpy(payload + 0x72A8, user_payload + 0x4000, remaining);

    *out_len = total_size;
    return payload;
}
