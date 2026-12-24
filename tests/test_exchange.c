// A complete exchange with a simulated mobile and a local APRS-IS stream.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "route.h"
#include "afsk.h"

static const char own[]="YO0GW-10";
static const char mobile[]="YO0MOB-7";
static route_t db;
static unsigned frames,lines;
static job_t job;
static int64_t now=100;

static void on_frame(const uint8_t *f,unsigned n)
{
    rf_meta_t m;
    char line[LINE_SIZE];
    result_t r=inspect_packet(f,n,own,line,&m);
    if (frames==1) {
        assert(r==BLOCKED && m.third && m.internet && !strcmp(m.source,own));
        assert(m.info_len==strlen(job.info) && !memcmp(m.info,job.info,m.info_len));
    } else {
        assert(r==ELIGIBLE && !m.repeated && !m.third && !strcmp(m.source,mobile));
        assert(observe_rf(&db,&m,true,now));
        if (!frames) assert(strstr(line,",qAO,YO0GW-10:!4500.00N/02500.00E>"));
        else assert(strstr(line,",qAO,YO0GW-10::YO0ABC   :ack17\r\n"));
    }
    frames++;
}

static bool pcm(void *ctx,const int16_t *samples,size_t n)
{
    (void)ctx;
    for (size_t i=0;i<n;i++) afsk_sample(samples[i]);
    return true;
}

static void packet(const char *from,const char *body)
{
    afsk_reset();
    assert(afsk_encode(from,body,2000,300,50,pcm,NULL));
    for (unsigned i=0;i<800;i++) afsk_sample(0);
    now+=1000;
}

static void internet(const char *line,void *ctx)
{
    (void)ctx;
    decision_t result=prepare_job(&db,line,own,now,&job);
    assert(result==(lines?ACCEPT:NONLOCAL));
    lines++;
}

int main(void)
{
    line_reader_t buffer={0};
    packet(mobile,"!4500.00N/02500.00E>");
    const char *input="# test\r\nYO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-8 :Alt SSID{16\r\n"
                      "YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 :Hello{17\r\n";
    for (size_t i=0;input[i];i++) feed_lines(&buffer,(const uint8_t *)input+i,1,internet,NULL);
    assert(lines==2 && !strcmp(job.info,"}YO0ABC>APRS,TCPIP,YO0GW-10*::YO0MOB-7 :Hello{17"));
    assert(recheck(&db,&job,now)==ACCEPT);
    tx_started(&db,&job,now);
    packet(own,job.info);
    tx_delivered(&db,&job,now);
    packet(mobile,":YO0ABC   :ack17");
    assert(frames==3 && db.messages==1);
    puts("PASS: synthetic mobile position -> addressed IS message -> third-party PCM -> mobile ACK, same ID");
}
