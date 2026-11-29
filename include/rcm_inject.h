#ifndef RCM_INJECT_H
#define RCM_INJECT_H

#include <stddef.h>

typedef enum {
    RCM_RESULT_SUCCESS,
    RCM_RESULT_DEVICE_NOT_FOUND,
    RCM_RESULT_READ_ID_FAILED,
    RCM_RESULT_PAYLOAD_BUILD_FAILED,
    RCM_RESULT_PAYLOAD_SEND_FAILED,
    RCM_RESULT_SWITCH_BUFFER_FAILED,
    RCM_RESULT_PATCHED_V1,
    RCM_RESULT_PATCHED_V2,
    RCM_RESULT_SMASH_ERROR,
    RCM_RESULT_CANCELLED,
} rcm_result_t;

typedef struct {
    rcm_result_t status;
    char device_id[64];
    char message[320];
    int controller_is_ehci;
} rcm_injection_result_t;

typedef void (*rcm_log_fn)(const char *line, void *ctx);

const char *rcm_result_summary(const rcm_injection_result_t *result);

const char *rcm_result_headline(const rcm_injection_result_t *result);

const char *rcm_result_detail(const rcm_injection_result_t *result);

rcm_injection_result_t rcm_inject(const char *payload_path,
    rcm_log_fn log, void *log_ctx, volatile int *cancel_flag);

#endif
