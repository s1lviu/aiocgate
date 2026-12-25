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

static void check_levels(void)
{
    int16_t pcm[RX_SAMPLES];
    rx_level_t level={0};
    for (unsigned i=0;i<RX_SAMPLES;i++) pcm[i]=i%2?-128:-80;
    rx_window_t w=rx_level(&level,pcm);
    assert(w.dc==-104 && w.peak==128 && w.varying && level.gain==RX_UNITY);
    // A short full-scale transient followed by the low MONI level on the Quansheng.
    for (unsigned i=0;i<88;i++) pcm[i]=32752;
    w=rx_level(&level,pcm);
    assert(w.clipped==88 && !level.hold && pcm[0]<=16384);
    for (unsigned n=0;n<25;n++) {
        for (unsigned i=0;i<RX_SAMPLES;i++) pcm[i]=i%2?32:-224;
        pcm[0]=-560;
        w=rx_level(&level,pcm);
        assert(!w.clipped && !level.hold && w.peak==560 && pcm[0]>=-16384);
    }
    assert(level.gain>28*RX_UNITY && pcm[0]<-15500);
    for (unsigned n=0;n<10;n++) {
        for (unsigned i=0;i<RX_SAMPLES;i++) pcm[i]=i%2?32500:-32500;
        w=rx_level(&level,pcm);
        assert(!w.clipped && !level.hold && level.gain<RX_UNITY && pcm[1]<=16384);
    }
    for (unsigned n=0;n<6;n++) {
        for (unsigned i=0;i<RX_SAMPLES;i++) pcm[i]=i%2?32752:-32768;
        w=rx_level(&level,pcm);
        assert(w.clipped==RX_SAMPLES && w.peak==32768 && pcm[0]==-16384);
        assert(!!level.hold==(n==5));
    }
    memset(pcm,0,sizeof pcm);
    for (unsigned n=0;n<200;n++) rx_level(&level,pcm);
    assert(!level.hold && level.gain==RX_UNITY);
    for (unsigned n=0;n<10;n++) {
        for (unsigned i=0;i<RX_SAMPLES;i++) pcm[i]=-32768;
        w=rx_level(&level,pcm);
        assert(!w.varying && !level.hold);
    }
    puts("PASS: RX gain, quiet DC, MONI click, weak audio, strong clean input, sustained overload, recovery");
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
    check_levels();
    puts("PASS: squelched DC offset, unmuted noise, busy audio, dropouts, two radio levels");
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
