#pragma once
#include "igate.h"

enum { LOG_SIZE=16, INBOX_SIZE=16, BUCKETS=288, BUCKET_MS=300000 };
typedef struct {
    int64_t at;
    const char *path,*reason;
    size_t len;
    char line[LINE_SIZE];
} log_entry_t;
typedef struct { uint32_t slot; uint16_t rx,tx,sent; } bucket_t;
typedef enum { RECEIVED, WAITING, ACKED, REFUSED, TIMEOUT, CANCELLED } delivery_t;
typedef struct {
    int64_t at,next;
    unsigned ticket,attempts,epoch;
    char peer[10],text[68],id[6];
    bool rf;
    delivery_t state;
} mail_t;

void station_init(void);
void log_packet(const char *path,const char *reason,const char *line);
void log_bytes(const char *path,const char *reason,const char *line,size_t n);
bool read_log(unsigned offset,log_entry_t *out);
bool read_message(unsigned index,mail_t *out);
void read_buckets(bucket_t *out,unsigned slot,unsigned n);
bool receive_message(const char *from,const char *info,bool rf);
bool compose(const char *peer,const char *text,bool rf);
bool pending_message(unsigned ticket,bool cancel);
void cancel_mail(bool rf_only);
bool station_tick(int fd);
bool queue_local(job_t *j);
