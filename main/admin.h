#pragma once
#include <stdbool.h>
#include "nvs.h"

#include "panel_cert.h"

#define PANEL_HTTP "HTTP"
bool admin_http(void);
bool save_access(const access_t *keys);

bool tune_from_text(const char *text);
void admin_load(nvs_handle_t h);
void admin_start(void);
void ota_diagnostics(void);
bool firmware_ota(void);
bool admin_running(void);
void lan_address(char out[16]);
