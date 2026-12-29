#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { INFO_MAX=256, PCM_BLOCK=480 };
typedef bool (*pcm_sink)(void *ctx, const int16_t *samples, size_t count);
bool levels_ok(unsigned level,unsigned lead,unsigned tail);
bool parse_tuning(const char *arg,unsigned out[4]);
void pack_address(uint8_t *a,const char *s,bool last);
bool afsk_via(const char *source,const char *info,size_t n,const uint8_t *addresses,unsigned addr_len,
              unsigned level,unsigned lead,unsigned tail,pcm_sink write,void *ctx);
bool afsk_encode(const char *source, const char *info, unsigned level, unsigned lead_ms,
                 unsigned tail_ms, pcm_sink write, void *ctx);
uint16_t ax25_crc(const uint8_t *bytes, size_t count);
