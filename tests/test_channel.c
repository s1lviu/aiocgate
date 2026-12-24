// Deterministic baseband tests. Never controls a real transmitter.
#include "gate.h"
#include "afsk.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void on_frame(const uint8_t *frame,unsigned len)
{
    (void)frame;
    (void)len;
    assert(0 && "unexpected frame");
}

static void check(unsigned hz,unsigned peak,unsigned background,bool expected)
{
    afsk_reset();
    unsigned complete=0, busy=0, tone=0;
    uint64_t energy=0;
    unsigned rng=4821;
    for (unsigned i=0;i<48000*3;i++) {
        rng=1664525u*rng+1013904223u;
        int noise=((int)(rng>>16)-32768)*(int)background/32768;
        int16_t v=peak*sin(6.283185307179586*hz*i/48000)+noise;
        energy+=(int)v*v;
        if (afsk_sample(v)) {
            assert(i%960==959);
            complete++;
            tone+=demod.tone_busy;
            busy+=channel_busy(1200,(unsigned)sqrt(energy/960.),false);
            energy=0;
        }
    }
    assert(complete==150 && busy==(expected?150u:0u));
    if (hz==1200 || hz==2200) assert(tone==complete);
}

int main(void)
{
    noise_profile_t p={0};
    demod.low_band=true;
    for (unsigned i=0;i<399;i++) assert(!learn_floor(&p,97,128,-96,true));
    assert(learn_floor(&p,97,128,-96,true)==97 && p.muted && p.peak==128);
    assert(!rx_busy(97,128,95,128,-94,true,false));
    assert(rx_busy(97,128,95,128,-94,false,false));
    assert(rx_busy(97,128,95,128,0,true,false));
    assert(rx_busy(97,128,95,750,-94,true,false));
    assert(rx_busy(97,128,849,21424,-94,true,false));
    assert(rx_busy(97,128,95,128,-94,true,true));
    demod.tone_busy=true;
    assert(rx_busy(97,128,95,128,-94,true,false));
    assert(!learn_floor(&p,97,128,-96,true) && !p.count);
    demod.tone_busy=demod.low_band=false;
    for (unsigned i=0;i<399;i++) assert(!learn_floor(&p,1200,4200,0,true));
    assert(learn_floor(&p,1200,4200,0,true)==1200 && !p.muted);
    assert(!rx_busy(1200,0,1100,4200,0,true,false));
    assert(!learn_floor(&p,0,0,0,false));
    assert(overload_hold(0,4)==0 && overload_hold(0,5)==60 && overload_hold(1,0)==0);
    puts("PASS: squelched DC offset, unmuted noise, clipping hold, busy audio, dropouts, two radio levels");
    assert(channel_busy(0,1200,false));
    assert(channel_busy(1200,1200,true));
    check(0,0,2080,false);
    check(0,0,0,true);
    check(0,0,8000,true);
    check(1200,1700,400,true);
    check(2200,1700,400,true);
    check(400,1700,0,true);
    afsk_reset();
    for (unsigned i=0;i<959;i++) assert(!afsk_sample(0));
    afsk_reset();
    assert(!afsk_sample(0));
    puts("PASS: fixed 20 ms windows, quiet noise, uncalibrated, dropout, clipping, low tone and both AFSK tones");
}
