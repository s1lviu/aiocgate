#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { REPORT_LEN=144, POSITION_LEN=32 };
typedef enum { WAIT, POSITION, BEACON_STATUS } report_kind;
typedef struct { int64_t next_pos, next_status; } schedule_t;

bool make_position(char *out, const char *call, const char *spec);
bool make_status(char *out, const char *call, int temp, int rssi, unsigned minutes,
                 bool audio, unsigned good, unsigned sent, unsigned errors);
report_kind due(const schedule_t *s, int64_t now);
void reported(schedule_t *s, report_kind kind, int64_t now);
bool operational_position(char *out,const char *saved,bool transmit);
bool telemetry_definition(char *out,const char *call,unsigned which);
bool telemetry_sample(char *out,const char *call,unsigned seq,int chip,int rssi,
                      unsigned rx,unsigned tx,unsigned err,bool usb,bool active);
