#pragma once
#include "gate.h"
#include "modem.h"

enum { HEARD_MAX=64, LOCAL_MS=30*60*1000, QUEUE_MS=30000, ASSOCIATED_MS=LOCAL_MS };
typedef struct {
    char call[10], path[90];
    int64_t direct, repeated, rf, internet, last, fix, heard;
    unsigned count;
    double lat, lon;
} station_t;
typedef enum { MESSAGE, ASSOCIATED, CAPABILITY, RF_TEST, PERSONAL, DIGI, KISS_DATA, RF_POSITION } tx_kind;
typedef struct {
    char info[INFO_MAX+1], from[10], to[10];
    size_t info_len;
    int64_t at;
    tx_kind kind;
    unsigned epoch, ticket;
    uint8_t addresses[70],addr_len;
} job_t;
typedef enum {
    ACCEPT, MALFORMED, UNSUPPORTED, PROHIBITED, SELF, NONLOCAL, ON_INTERNET,
    HEARD_SENDER, REPEAT, OLD, LIMIT, NO_POSITION, FULL, CHANNEL_BUSY, INHIBIT, HISTORY_FULL, DECISIONS
} decision_t;
extern const char *const reasons[DECISIONS];
typedef struct {
    station_t stations[HEARD_MAX];
    struct { char from[10], to[10]; int64_t after; } pending[8];
    struct { int64_t at; size_t len; char info[INFO_MAX], from[10], to[10]; } recent[8];
    unsigned next, npos, messages;
    int64_t query, overflow;
} route_t;
bool parse_fix(const char *text, size_t n, double *lat, double *lon);
int distance_m(double lat, double lon, double n, double e);
decision_t locality(const route_t *r, const station_t *s, int64_t now);
bool observe_rf(route_t *r, const rf_meta_t *meta, bool accepted, int64_t now);
unsigned local_count(const route_t *r, int64_t now);
decision_t prepare_job(route_t *r, const char *line, size_t size, const char *own, int64_t now, job_t *job);
decision_t query_job(route_t *r, const rf_meta_t *meta, int64_t now, job_t *job);
decision_t recheck(const route_t *r, const job_t *job, int64_t now);
void tx_started(route_t *r, const job_t *job, int64_t now);
void tx_delivered(route_t *r, const job_t *job, int64_t now);
typedef struct { char buf[LINE_SIZE]; unsigned used; bool discard; } line_reader_t;
typedef void (*line_fn)(const char *line, size_t size, void *ctx);
void feed_lines(line_reader_t *r, const uint8_t *bytes, size_t n, line_fn handle, void *ctx);
