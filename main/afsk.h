#pragma once
#include <stdbool.h>
#include <stdint.h>

static void on_frame(const uint8_t *frame, unsigned len);

#include "modem.h"
#include <string.h>

typedef struct {
    uint8_t data[331];
    unsigned bits,ones;
    bool synced,tone,previous;
    float phase;
} slicer_t;

typedef struct {
    slicer_t channel[5];
    int window[10],dc;
    float mark,space;
} detector_t;

static struct {
    detector_t flat,emphasis;
    int sum,count,pos,fir[21],previous;
    uint32_t samples,last;
    bool decoded;
    unsigned carrier, crossings, interval;
    bool positive, tone_busy, low_band;
    uint8_t rejected[331];
    unsigned rejected_len;
    uint32_t rejected_at;
} demod;

static inline void afsk_reset(void)
{
    memset(&demod,0,sizeof demod);
}

static void hdlc_bit(slicer_t *c, bool bit)
{
    if (bit) {
        if (++c->ones>=7) c->synced=false;
    } else {
        unsigned run=c->ones;
        c->ones=0;
        if (run==6) {
            unsigned len=c->bits/8;
            if (c->synced && c->bits%8==7 && len>=19 &&
                (!demod.decoded || demod.samples-demod.last>60)) {
                if (ax25_crc(c->data,len)==0xf0b8) {
                    demod.last=demod.samples;
                    demod.decoded=true;
                    demod.rejected_len=0;
                    on_frame(c->data,len);
                } else if (c==demod.flat.channel) {
                    memcpy(demod.rejected,c->data,len);
                    demod.rejected_len=len;
                    demod.rejected_at=demod.samples;
                }
            }
            c->synced=true;
            c->bits=0;
            return;
        }
        if (run==5) return;
    }
    if (c->bits>=sizeof(c->data)*8) c->synced=false;
    if (!c->synced) return;
    if (c->bits%8==0) c->data[c->bits/8]=0;
    c->data[c->bits/8] |= bit << (c->bits%8);
    c->bits++;
}

// One symbol at 12 kHz. Share the timing-independent tone estimates among slicers.
static inline void detect(detector_t *d,int sample)
{
    d->dc+=sample-d->window[demod.pos];
    d->window[demod.pos]=sample;
    const float mark=1.618034f,space=0.8134733f;
    float m1=0,m2=0,s1=0,s2=0,total=0;
    for (int i=0;i<10;i++) {
        float x=d->window[(demod.pos+1+i)%10]-0.1f*d->dc;
        total+=x*x;
        float m=x+mark*m1-m2,s=x+space*s1-s2;
        m2=m1; m1=m; s2=s1; s1=s;
    }
    float a=m1*m1+m2*m2-mark*m1*m2,b=s1*s1+s2*s2-space*s1*s2;
    if (d==&demod.flat && total>640000 && (a>3.9f*total || b>3.9f*total)) demod.carrier++;
    d->mark=0.6f*a+0.4f*d->mark;
    d->space=0.6f*b+0.4f*d->space;
    const float bias[5]={1.0f,0.35f,2.85f,0.6f,1.67f};
    for (unsigned i=0;i<5;i++) {
        slicer_t *c=d->channel+i;
        bool next=d->mark>bias[i]*d->space;
        if (next!=c->tone) c->phase+=0.25f*((c->phase<5?0:10)-c->phase);
        c->tone=next;
        if (c->phase>=5 && c->phase<6) {
            hdlc_bit(c,c->tone==c->previous);
            c->previous=c->tone;
        }
        c->phase++;
        if (c->phase>=10) c->phase-=10;
    }
}

// 48 kHz PCM -> 12 kHz, then a symmetric 700-2750 Hz Hamming FIR (Q12).
// Signal a completed 20 ms window independently of USB transfer boundaries.
static bool afsk_sample(int16_t sample)
{
    demod.sum+=sample;
    if (++demod.count!=4) return false;
    demod.samples++;
    if (demod.rejected_len && demod.samples-demod.rejected_at>60) {
        on_frame(demod.rejected,demod.rejected_len);
        demod.rejected_len=0;
    }
    static const int taps[11]={15,8,-29,-58,-9,-24,-332,-639,-244,807,1399};
    int *v=demod.fir;
    memmove(v,v+1,20*sizeof *v);
    v[20]=demod.sum;
    demod.crossings+=demod.positive!=(demod.sum>=0);
    demod.positive=demod.sum>=0;
    demod.sum=demod.count=0;
    int filtered=taps[10]*v[10];
    for (int i=0;i<10;i++) filtered+=taps[i]*(v[i]+v[20-i]);
    filtered/=4096;
    detect(&demod.flat,filtered);
    // A first difference restores the higher tone after FM de-emphasis.
    detect(&demod.emphasis,filtered-demod.previous);
    demod.previous=filtered;
    demod.pos=(demod.pos+1)%10;
    if (++demod.interval<240) return false;
    // Require tone dominance in over 70% of a 20 ms window. Slow crossings also inhibit TX.
    demod.tone_busy=demod.carrier>168;
    demod.low_band=demod.crossings<28;
    demod.carrier=demod.crossings=demod.interval=0;
    return true;
}

static inline bool channel_busy(unsigned floor,unsigned rms,bool clipped)
{
    return !floor || clipped || demod.tone_busy || demod.low_band || rms>floor*2+32 || rms*2<floor;
}

typedef struct { unsigned count,sum,peak; bool muted; } noise_profile_t;

// An AIOC with the radio squelched can have a small DC offset and no zero crossings.
// Learn 400 consecutive quiet 20 ms windows. Never learn an AFSK burst as idle.
static inline unsigned learn_floor(noise_profile_t *p,unsigned rms,unsigned peak,int dc,bool varying)
{
    unsigned bias=dc<0?(unsigned)-dc:(unsigned)dc;
    bool muted=peak<=512 && bias*10>=rms*9;
    if (!varying || !rms || rms>4000 || peak>=32440 || demod.tone_busy ||
        (!muted && (demod.low_band || peak>rms*8))) {
        *p=(noise_profile_t){0};
        return 0;
    }
    if (p->count) {
        unsigned avg=p->sum/p->count;
        if (p->muted!=muted || rms*4<avg*3 || rms*4>avg*5)
            *p=(noise_profile_t){0};
    }
    p->muted=muted;
    if (peak>p->peak) p->peak=peak;
    p->sum+=rms;
    if (++p->count<400) return 0;
    return (p->sum+200)/400;
}

static inline bool rx_busy(unsigned floor,unsigned quiet_peak,unsigned rms,unsigned peak,
                           int dc,bool varying,bool clipped)
{
    if (!varying) return true;
    if (!quiet_peak) return channel_busy(floor,rms,clipped);
    unsigned bias=dc<0?(unsigned)-dc:(unsigned)dc;
    return !floor || clipped || demod.tone_busy || bias*10<rms*9 ||
           peak>quiet_peak+quiet_peak/4 || rms*4<floor*3 || rms*4>floor*5;
}

static inline unsigned overload_hold(unsigned previous,unsigned saturated)
{
    return saturated>=5 ? 60 : (previous ? previous-1 : 0);
}
