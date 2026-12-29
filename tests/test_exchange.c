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
    packet_t packet;
    result_t r=inspect_packet(f,n,own,&packet,&m);
    if (frames==1) {
        assert(r==BLOCKED && m.third && m.internet && !strcmp(m.source,own));
        assert(m.info_len==job.info_len && !memcmp(m.info,job.info,m.info_len));
    } else {
        assert(r==ELIGIBLE && !m.repeated && !m.third && !strcmp(m.source,mobile));
        assert(observe_rf(&db,&m,true,now));
        if (!frames) assert(strstr(packet.line,",qAO,YO0GW-10:!4500.00N/02500.00E>"));
        else assert(strstr(packet.line,",qAO,YO0GW-10::YO0ABC   :ack17\r\n"));
    }
    frames++;
}

static bool pcm(void *ctx,const int16_t *samples,size_t n)
{
    (void)ctx;
    for (size_t i=0;i<n;i++) afsk_sample(samples[i]);
    return true;
}

static void packet(const char *from,const char *body,size_t n)
{
    afsk_reset();
    assert(afsk_via(from,body,n,NULL,0,2000,300,50,pcm,NULL));
    for (unsigned i=0;i<800;i++) afsk_sample(0);
    now+=1000;
}

static void internet(const char *line,size_t size,void *ctx)
{
    (void)ctx;
    decision_t result=prepare_job(&db,line,size,own,now,&job);
    assert(result==(lines?ACCEPT:NONLOCAL));
    lines++;
}

int main(void)
{
    line_reader_t buffer={0};
    const char pos[]="!4500.00N/02500.00E>",ack[]=":YO0ABC   :ack17";
    packet(mobile,pos,sizeof pos-1);
    const char input[]="# test\r\nYO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-8 :Alt SSID{16\r\n"
                       "YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 :Hello\0\xff\x1c  {17\r\n";
    const char expected[]="}YO0ABC>APRS,TCPIP,YO0GW-10*::YO0MOB-7 :Hello\0\xff\x1c  {17";
    for (size_t i=0;i<sizeof input-1;i++) feed_lines(&buffer,(const uint8_t *)input+i,1,internet,NULL);
    assert(lines==2 && job.info_len==sizeof expected-1 && !memcmp(job.info,expected,job.info_len));
    assert(recheck(&db,&job,now)==ACCEPT);
    tx_started(&db,&job,now);
    packet(own,job.info,job.info_len);
    tx_delivered(&db,&job,now);
    packet(mobile,ack,sizeof ack-1);
    assert(frames==3 && db.messages==1);
    puts("PASS: synthetic mobile position -> addressed IS message -> third-party PCM -> mobile ACK, same ID");
}
