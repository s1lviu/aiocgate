#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { LINE_SIZE = 513 };
typedef enum { NOT_UI, BAD_FCS, BLOCKED, ELIGIBLE } result_t;
typedef struct { uint32_t when; char line[LINE_SIZE]; } packet_t;
typedef enum { RF_NONE,RF_BAD_HEADER,RF_QUERY,RF_CONTROL,RF_EMPTY,RF_SELF,RF_LENGTH,RF_REASONS } rf_reason_t;
extern const char *const rf_reasons[RF_REASONS];
typedef struct {
    rf_reason_t reason;
    char source[10], dest[10], path[90];
    bool repeated, third, internet, query;
    const uint8_t *info;
    size_t info_len;
} rf_meta_t;

bool ax_header(const uint8_t *f,unsigned n,char out[112]);
bool ax_address(const char *s, size_t n);
result_t inspect_packet(const uint8_t *frame, size_t len, const char *igate,
                        char line[LINE_SIZE], rf_meta_t *meta);
bool station_id(const char *s);
result_t format_packet(const uint8_t *frame, size_t len, const char *igate,
                       char line[LINE_SIZE]);
bool duplicate(const packet_t *packet);
int login_result(const char *response, const char *call);
int login_is(int fd, const char *call);
bool send_text(int fd, const char *s);
