#pragma once
#include "route.h"

enum { AX_MAX=328, KISS_MAX=2*AX_MAX+3 };
typedef struct {
    uint8_t bytes[AX_MAX+1];
    unsigned used;
    bool started,escape;
} kiss_reader_t;
unsigned kiss_encode(const uint8_t *frame,unsigned n,uint8_t out[KISS_MAX]);
void kiss_feed(kiss_reader_t *r,const uint8_t *p,unsigned n,void (*receive)(const uint8_t *,unsigned));
bool kiss_job(const uint8_t *f,unsigned n,const char *own,job_t *j);
bool digi_job(const uint8_t *f,const rf_meta_t *m,const char *own,unsigned mode,job_t *j);
void kiss_start(void);
void kiss_forward(const uint8_t *frame,unsigned n);
