#pragma once
#include "gate.h"
#include "beacon.h"
#include "route.h"
#include <stdatomic.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef struct { char ssid[33], password[64], call[10], reserved[6]; } config_t;
extern config_t config;
typedef struct {
    char spec[POSITION_LEN],model[21],comment[24],host[2][64];
    uint16_t port[2],rf_minutes;
    uint8_t telemetry,digi,kiss;
} options_t;
typedef struct { config_t credentials; options_t opts; } profile_t;
extern options_t options;
bool config_ok(const config_t *c);
bool check_profile(const profile_t *p,char out[REPORT_LEN]);
bool parse_profile(char *text,profile_t *next);
bool save_trial(char *text);
extern char position[REPORT_LEN];
extern QueueHandle_t packets;
enum { IS_OFF, IS_WAIT, IS_LOGIN, IS_UP, IS_REJECTED, IS_UNEXPECTED };
typedef struct {
    atomic_uint rx, audio_seconds, usb_starts, audio_errors, peak, good, bad, blocked, rf_reason;
    atomic_uint wifi, wifi_error, wifi_losses, sessions, is, sent, dropped;
    atomic_uint positions, reports;
    atomic_uint rms, clip_ppm, dcd, idle, tx, ptt, tx_err, approved, rejected, bench_ok;
    atomic_uint loud, quiet_peak, learned, rx_gain, decoder_peak, rx_unity;
    atomic_uint rf_id, rf_sent, rf_next;
    atomic_bool autonomous, recalibrate, tx_saved, tx_pending, tx_save_error;
    atomic_int usb_rc;
    atomic_uint tx_stage, underruns;
    atomic_uint last_reason, hid, tx_active, tx_epoch, bench, telemetry;
    atomic_bool publish_telemetry;
    atomic_bool updating, testing, recovering, kiss_connected, kiss_ready;
    atomic_uint is_server, recoveries, digi_tx, kiss_tx, rf_positions;
    atomic_int chip, rssi;
} stats_t;
extern stats_t stats;
static inline bool auto_configured(void) { return stats.tx_saved || stats.tx_save_error; }
static inline uint32_t now_ms(void) { return esp_timer_get_time()/1000; }

void setup_config(void);
void start_network(void);
void update_metrics(bool force);
int serve_is(int fd);
static inline int64_t tick_ms(void) { return 1+esp_timer_get_time()/1000; }
typedef enum { RX_ONLY, TWO_WAY, BENCH, LOAD_TEST } mode_t_radio;
typedef struct { atomic_uint amplitude, lead_ms, tail_ms, noise; } tuning_t;
extern tuning_t tuning;
void init_location(void);
void gateway_init(void);
void receive_frame(const uint8_t *frame,unsigned len);
void incoming(const char *line, size_t size, void *ctx);
void cancel_tx(void);
bool change_mode(mode_t_radio mode);
bool web_start(unsigned ticket);
bool can_auto_start(void);
bool auto_start(void);
bool set_autonomous(bool enable);
void resume_if_ready(void);
void network_pause(void);
bool web_ping(unsigned ticket);
bool ready_to_gate(void);
bool queue_rf_test(void);
bool next_job(job_t *j);
bool commit_job(job_t *j,bool reserve);
bool tx_window_valid(void);
bool renew_supervision(void);
void complete_job(const job_t *j,bool delivered);
unsigned heard_snapshot(station_t *out, unsigned index, decision_t *area);
int station_distance(const station_t *s);
void print_heard(void);
void signal_busy(unsigned ms);
bool idle_channel(void);
