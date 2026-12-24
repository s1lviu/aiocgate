// Unix socket pair only. No radio, public APRS-IS connection or system clock changes.
#include "board.h"
#include "afsk.h"
#include "uplink.c"
#include <unistd.h>

static int peer;
static unsigned step;
tuning_t tuning={.noise=1200};

void update_metrics(bool force)
{
    (void)force;
    stats.rssi=-55;
    stats.chip=30;
}

static void on_frame(const uint8_t *f,unsigned len) { receive_frame(f,len); }

static bool play(void *arg,const int16_t *pcm,size_t n)
{
    (void)arg;
    for (size_t i=0;i<n;i++) afsk_sample(pcm[i]);
    return true;
}

static void mobile(const char *body)
{
    afsk_reset();
    assert(afsk_encode("YO0MOB-7",body,2000,300,50,play,NULL));
    for (int i=0;i<800;i++) afsk_sample(0);
    assert(queued==1);
}

#define IS_MSG "YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 "
#define POS "!4500.00N/02500.00E>"
#define LOGIN "user YO0GW-10 pass 19946 vers AIOCgate host\r\n"
static void exchange(void)
{
    assert(stats.is==IS_UP && !stats.ptt);
    switch (step++) {
    case 0:
        mobile(POS);
        assert(send_text(peer,IS_MSG));
        break;
    case 1:
        assert(stats.sent==1 && !used && !stats.approved);
        assert(send_text(peer,":Hello{17\r\nYO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-8 :Two{18\r\n"));
        mobile(POS);
        break;
    case 2:
        assert(!used && stats.approved==1 && stats.last_reason==NONLOCAL && stats.duplicates==1);
        assert(change_mode(TWO_WAY));
        mobile(">local");
        assert(send_text(peer,IS_MSG ":Hello{17\r\n"));
        break;
    case 3: {
        job_t j;
        assert(used==1 && !next_job(&j));
        vTaskDelay(1800);
        assert(next_job(&j) && commit_job(&j,true));
        assert(!strcmp(j.info,"}YO0ABC>APRS,TCPIP,YO0GW-10*::YO0MOB-7 :Hello{17"));
        complete_job(&j,true);
        mobile(":YO0ABC   :ack17");
        assert(send_text(peer,IS_MSG ":De anulat{18\r\n" IS_MSG));
        break;
    }
    case 4:
        assert(used==1 && stats.sent==3);
        mobile(">expired");
        vTaskDelay(5001);
        assert(shutdown(peer,SHUT_WR)==0);
        break;
    default: assert(0);
    }
}

static void idle(void) { assert(!used && !stats.tx_active && !stats.ptt); }

static void server(const char *reply,int result,const char *expected)
{
    int fd[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    peer=fd[1];
    assert(send_text(peer,"# test\r\n# logresp YO0GW-10 ") && send_text(peer,reply));
    assert(serve_is(fd[0])==result);
    assert(!used && !queued && !stats.tx_active && !stats.ptt);
    close(fd[0]);
    char text[1024]={0};
    ssize_t n=recv(peer,text,sizeof text,MSG_WAITALL);
    assert(n==(ssize_t)strlen(expected) && !strcmp(text,expected));
    close(peer);
}

static void schedule(void)
{
    int fd[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    assert(make_position(position,config.call,"YO0GW-10 4500.00N 02500.00E"));
    stats=(stats_t){.rx=1,.wifi=1,.is=IS_UP,.publish_telemetry=true};
    unsigned samples=0,definitions=0;
    for (unsigned sec=0;sec<72*3600;sec++) {
        clock_us=(int64_t)sec*1000000;
        assert(publish_due(fd[0]) && telemetry_due(fd[0]));
        if (sec%1800==0 || sec%1800==15 || (sec%43200>=30 && sec%43200<=60 && sec%10==0) ||
            sec%1800==70) {
            char line[256];
            ssize_t n=recv(fd[1],line,sizeof line-1,MSG_DONTWAIT);
            if (n<0) fprintf(stderr,"missing report at simulated second %u\n",sec);
            assert(n>2);
            line[n]=0;
            assert(strstr(line,"\r\n")==line+n-2 && strstr(line,"YO0GW-10>APZAIG,TCPIP*:")==line);
            if (sec%1800==0) assert(!strcmp(line,position));
            else if (sec%1800==15) assert(strstr(line,":>Chip 30C WiFi -55dBm"));
            else if (sec%1800==70) {
                char seq[40];
                snprintf(seq,sizeof seq,":T#%03u,040,072,000,000,000,10000000",samples++);
                assert(strstr(line,seq));
            } else {
                const char *names[]={"PARM.","UNIT.","EQNS.","BITS."};
                assert(strstr(line,names[definitions++%4]));
            }
        }
    }
    assert(samples==144 && definitions==24 && stats.positions==144 && stats.reports==144);
    close(fd[0]);
    char extra;
    assert(read(fd[1],&extra,1)==0);
    close(fd[1]);
}

int main(void)
{
    stats=(stats_t){.rx=1,.hid=1,.wifi=1};
    gateway_init();
    clock_us=(INT64_C(4294967296)-1200)*1000;
    on_poll=exchange;
    server("unverified, test\r\n",-1,LOGIN);
    assert(stats.is==IS_REJECTED && !stats.sessions);
    server("verified, test\r\n",1,LOGIN
           "YO0MOB-7>APZAIG,qAO,YO0GW-10:" POS "\r\n"
           "YO0MOB-7>APZAIG,qAR,YO0GW-10:>local\r\n"
           "YO0MOB-7>APZAIG,qAR,YO0GW-10::YO0ABC   :ack17\r\n");
    assert(step==5 && stats.is==IS_WAIT && stats.dropped==1 && stats.sessions==1);
    int64_t start=tick_ms();
    unsigned accepted=stats.approved;
    on_poll=idle;
    server("verified, test\r\n:Orphan{19\r\n",1,LOGIN);
    assert(stats.sessions==2 && stats.approved==accepted && tick_ms()-start==120000);
    puts("PASS: verified socket, qAO/qAR, duplicate, simulated ACK, expiry, disconnect, no replay, idle timeout");
    schedule();
    puts("PASS: 72 simulated hours, 144 positions, 144 status reports, 144 telemetry samples, 24 definitions");
}
