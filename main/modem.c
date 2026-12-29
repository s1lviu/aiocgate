#include "modem.h"
#include "gate.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

bool levels_ok(unsigned level,unsigned lead,unsigned tail)
{
    return level>=100 && level<=24000 && lead>=60 && lead<=700 && tail>=10 && tail<=200;
}

bool parse_tuning(const char *arg,unsigned out[4])
{
    if (strncmp(arg,"SET ",4)) return false;
    arg+=4;
    for (unsigned i=0;i<4;i++) {
        size_t n=strspn(arg,"0123456789");
        if (!n || n>5 || arg[n]!=(i==3 ? 0 : ' ')) return false;
        out[i]=(unsigned)atoi(arg);
        arg+=n+1;
    }
    return levels_ok(out[0],out[1],out[2]) && out[3]>0 && out[3]<=4000;
}

typedef struct {
    int16_t wave[240], pcm[PCM_BLOCK];
    unsigned phase, count, ones;
    bool mark;
    pcm_sink write;
    void *ctx;
} modulator_t;

// 1200 and 2200 Hz are 6 and 11 steps through 240 phases at 48 kHz.
static bool bit(modulator_t *m, bool value)
{
    if (!value) m->mark=!m->mark;
    for (unsigned i=0;i<40;i++) {
        m->pcm[m->count++]=m->wave[m->phase];
        m->phase=(m->phase+(m->mark ? 6 : 11))%240;
        if (m->count==PCM_BLOCK) {
            if (!m->write(m->ctx,m->pcm,m->count)) return false;
            m->count=0;
        }
    }
    return true;
}

static bool flags(modulator_t *m, unsigned ms)
{
    unsigned n=(ms*1200u+7999)/8000;
    for (unsigned i=0;i<n;i++)
        for (unsigned j=0;j<8;j++)
            if (!bit(m,(0x7e>>j)&1)) return false;
    return true;
}

void pack_address(uint8_t *a, const char *s, bool last)
{
    unsigned i=0;
    while (*s && *s!='-') a[i++]=(uint8_t)*s++<<1;
    while (i<6) a[i++]=' '<<1;
    a[6]=(last ? 0x61 : 0xe0) | (*s ? (unsigned)atoi(s+1)<<1 : 0);
}

bool afsk_encode(const char *source, const char *info, unsigned level, unsigned lead_ms,
                 unsigned tail_ms, pcm_sink write, void *ctx)
{
    return afsk_via(source,info,strlen(info),NULL,0,level,lead_ms,tail_ms,write,ctx);
}

bool afsk_via(const char *source,const char *info,size_t n,const uint8_t *addresses,unsigned addr_len,
              unsigned level,unsigned lead_ms,unsigned tail_ms,pcm_sink write,void *ctx)
{
    if (!station_id(source) || !n || n>INFO_MAX || !write ||
        (!addr_len && (memchr(info,'\r',n) || memchr(info,'\n',n))) ||
        !levels_ok(level,lead_ms,tail_ms)) return false;
    uint8_t frame[74+INFO_MAX];
    if (addr_len) {
        if (!addresses || addr_len<14 || addr_len>70 || addr_len%7) return false;
        memcpy(frame,addresses,addr_len);
    } else {
        pack_address(frame,"APZAIG",false);
        pack_address(frame+7,source,true);
        addr_len=14;
    }
    frame[addr_len]=3;
    frame[addr_len+1]=0xf0;
    memcpy(frame+addr_len+2,info,n);
    n+=addr_len+2;
    uint16_t crc=(uint16_t)~ax25_crc(frame,n);
    frame[n++]=crc;
    frame[n++]=crc>>8;

    modulator_t m={.write=write,.ctx=ctx};
    for (unsigned k=0;k<240;k++)
        m.wave[k]=(int16_t)lroundf(level*sinf(6.28318530718f*k/240));
    if (!flags(&m,lead_ms)) return false;
    for (size_t i=0;i<n;i++) {
        for (unsigned j=0;j<8;j++) {
            bool one=(frame[i]>>j)&1;
            if (!bit(&m,one)) return false;
            m.ones=one ? m.ones+1 : 0;
            if (m.ones==5) {
                if (!bit(&m,false)) return false;
                m.ones=0;
            }
        }
    }
    return flags(&m,tail_ms) && (!m.count || write(m.ctx,m.pcm,m.count));
}
