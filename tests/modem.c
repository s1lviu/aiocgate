// File-only modem harness. Never opens a device or a network socket.
#include <stdio.h>
#include <string.h>
#include "route.h"
#include "modem.h"
#include "afsk.h"

static int raw;
static unsigned gps,mice,standard;
static unsigned last_dcd, no_carrier, valid, routed, refused[RF_REASONS];

static void on_frame(const uint8_t *f,unsigned len)
{
    if (raw) {
        if (len>=2 && ax25_crc(f,len)==0xf0b8) {
            char text[LINE_SIZE];
            rf_meta_t meta;
            result_t state=inspect_packet(f,len,"YO0RX-10",text,&meta);
            routed+=state==ELIGIBLE;
            if (state==ELIGIBLE) {
                route_t one={0};
                observe_rf(&one,&meta,true,1);
                if (one.stations[0].fix) {
                    if (*meta.info=='$') gps++;
                    else if (*meta.info=='\x60' || *meta.info=='\'') mice++;
                    else standard++;
                }
            }
            if (state==BLOCKED) refused[meta.reason]++;
            valid++;
            if (!last_dcd || demod.samples-last_dcd>4200) no_carrier++;
            for (unsigned i=0;i<len-2;i++) printf("%02x",f[i]);
            putchar('\n');
        }
        return;
    }
    char line[LINE_SIZE];
    result_t r=format_packet(f,len,"YO0RX-10",line);
    if (r==ELIGIBLE) fputs(line,stdout);
    else if (r==BLOCKED) puts("[blocked]");
}

static bool sink(void *file, const int16_t *p, size_t count)
{
    return fwrite(p,2,count,file)==count;
}

int main(int argc, char **argv)
{
    raw=argc==2 && !strcmp(argv[1],"--frames");
    if (argc==2 && !raw) return !afsk_encode("YO0TX-10",argv[1],8000,200,40,sink,stdout);
    if (argc!=1 && !raw) return 2;
    rx_level_t level={0};
    int16_t sample[RX_SAMPLES];
    size_t n;
    while ((n=fread(sample,sizeof *sample,RX_SAMPLES,stdin))) {
        memset(sample+n,0,(RX_SAMPLES-n)*sizeof *sample);
        rx_level(&level,sample);
        for (size_t i=0;i<n;i++)
            if (afsk_sample(sample[i]) && demod.tone_busy) last_dcd=demod.samples;
    }
    if (raw) {
        fprintf(stderr,"DCD in previous 350 ms: %u/%u, RF->IS eligible %u",valid-no_carrier,valid,routed);
        for (unsigned i=1;i<RF_REASONS;i++) if (refused[i])
            fprintf(stderr,", %s %u",rf_reasons[i],refused[i]);
        fprintf(stderr,", positions standard/compressed %u Mic-E %u GPS %u\n",standard,mice,gps);
    }
    return ferror(stdin)!=0;
}
