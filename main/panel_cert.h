#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t reserved[32]; // Keep the existing web1 certificate layout.
    uint16_t cert_len, key_len;
    uint8_t cert[640], key[176];
} access_t;

bool add_panel_name(access_t *web, const char *name);
