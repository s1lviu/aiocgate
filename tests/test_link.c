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
    unsigned before=queued;
    afsk_reset();
    assert(afsk_encode("YO0MOB-7",body,2000,300,50,play,NULL));
    for (int i=0;i<800;i++) afsk_sample(0);
    assert(queued==before+1);
}

#define IS_MSG "YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 "
#define POS "!4500.00N/02500.00E>"
#define LOGIN "user YO0GW-10 pass 19946 vers AIOCgate host\r\n"
#define BINARY ">\x1c\0\xff\xc3\x28,qAO,\0  "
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
        assert(!used && stats.approved==1 && stats.last_reason==NONLOCAL && stats.sent==2);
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
        assert(used==1 && stats.sent==4);
        afsk_reset();
        assert(afsk_via("YO0MOB-7",BINARY,sizeof BINARY-1,NULL,0,2000,300,50,play,NULL));
        for (int i=0;i<800;i++) afsk_sample(0);
        assert(queued==1);
        break;
    case 5:
        assert(stats.sent==5);
        mobile(">expired");
        vTaskDelay(5001);
        break;
    case 6:
        mobile(">previous session");
        rf[0].session--;
        break;
    case 7:
        mobile(">queued at EOF");
        mobile(">never replayed");
        assert(shutdown(peer,SHUT_WR)==0);
        break;
    default: assert(0);
    }
}

static void idle(void) { assert(!used && !stats.tx_active && !stats.ptt); }

static void wrappers(void)
{
    uint8_t f[274];
    pack_address(f,"APRS",false);
    pack_address(f+7,"YO0MOB-7",true);
    f[14]=3;
    f[15]=0xf0;
    rf_meta_t m;
    packet_t out;
#define CHECK(body,result) do { \
    size_t n=sizeof(body)-1; \
    memcpy(f+16,body,n); \
    unsigned crc=~ax25_crc(f,16+n); \
    f[n+16]=crc; f[n+17]=crc>>8; \
    assert(inspect_packet(f,18+n,config.call,&out,&m)==result); \
} while (0)
    CHECK("}YO0AA>APRS:}YO0BB>APRS,WIDE1-1*:" BINARY "\r\nignored",ELIGIBLE);
    const char expected[]="YO0BB>APRS,WIDE1-1*,qAO,YO0GW-10:" BINARY "\r\n";
    assert(out.len==sizeof expected-1 && !memcmp(out.line,expected,out.len));
    CHECK("}YO0AA>APRS:}YO0BB>APRS,TCPIP,YO0GW-1*:>loop",BLOCKED);
    assert(m.third && m.internet);
    CHECK("}YO0AA-IS>APRS,TCPIP,YO0GW-1*:>loop",BLOCKED);
    assert(m.internet);
    CHECK("}YO0AA>APRS,TCPIPX:>TCPIP",ELIGIBLE);
    assert(!m.internet);
    CHECK("}YO0AA>APRS,NOGATE*:>stop",BLOCKED);
    CHECK("}YO0AA>APRS:}YO0BB>APRS,RFONLY-1:>stop",BLOCKED);
    CHECK("}YO0AA>APRS:}YO0GW-10>APRS:>own",BLOCKED);
    CHECK("}YO0AA>APRS:\0after  ",ELIGIBLE);
    CHECK("}YO0AA>APRS,\0TCPIP:>bad",BLOCKED);
    CHECK("}YO0AA>APRS:?IGATE?",BLOCKED);
    assert(!m.query);
    CHECK("?IGATE?\r\njunk",BLOCKED);
    assert(!m.query);
    CHECK("?IGATE?\r\n",BLOCKED);
    assert(m.query);
    CHECK(":YO0GW-10 :Hello{01\0broken",ELIGIBLE);
    receive_frame(f,18+m.raw_len);
    CHECK(":YO0GW-10 :Hello{01\rignored",ELIGIBLE);
    receive_frame(f,18+m.raw_len);
    mail_t mail;
    assert(!read_message(0,&mail) && !queued);
    const char header[]="YO0MOB-7>APRS,qAO,YO0GW-10:";
    for (unsigned i=0;i<256;i++) f[16+i]=(i==10 || i==13) ? 0 : i;
    unsigned crc=~ax25_crc(f,272);
    f[272]=crc;
    f[273]=crc>>8;
    assert(inspect_packet(f,sizeof f,config.call,&out,&m)==ELIGIBLE);
    assert(out.len==sizeof header-1+256+2 && !memcmp(out.line,header,sizeof header-1));
    assert(!memcmp(out.line+sizeof header-1,f+16,256) && !memcmp(out.line+out.len-2,"\r\n",2));
#undef CHECK
    puts("PASS: nested paths, binary content, loop prevention, exact internet markers, no partial local ACK");
}

static void boundaries(void)
{
    const char prefix[]="YO0SRC-7>APRS,qAO,YO0GW-10:";
    const size_t h=sizeof prefix-1;
    const uint8_t markers[]={0,'\r','\n'};
    uint8_t f[18+INFO_MAX];
    pack_address(f,"APRS",false);
    pack_address(f+7,"YO0SRC-7",true);
    f[14]=3;
    f[15]=0xf0;
    for (unsigned n=1;n<=INFO_MAX;n++) {
        memset(f+16,' ',n);
        for (unsigned pos=0;pos<n;pos++) {
            for (unsigned k=0;k<sizeof markers;k++) {
                f[16+pos]=markers[k];
                unsigned crc=~ax25_crc(f,16+n);
                f[16+n]=crc;
                f[17+n]=crc>>8;
                packet_t out;
                rf_meta_t m;
                size_t end=markers[k]?pos:n;
                result_t r=inspect_packet(f,n+18,config.call,&out,&m);
                assert(m.raw_len==n && m.info_len==end);
                if (!end) { assert(r==BLOCKED && m.reason==RF_EMPTY); continue; }
                assert(r==ELIGIBLE && out.len==h+end+2);
                assert(!memcmp(out.line,prefix,h) && !memcmp(out.line+h,f+16,end));
                assert(!memcmp(out.line+h+end,"\r\n",2));
            }
            f[16+pos]=' ';
        }
    }
    puts("PASS: NUL, CR and LF at every offset for each length from 1 through 256 bytes");
}

static void check_server(const char *reply,int result,const char *expected,size_t size)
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
    assert(n==(ssize_t)size && !memcmp(text,expected,size));
    close(peer);
}
#define server(reply,result,expected) check_server(reply,result,expected,sizeof(expected)-1)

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
           "YO0MOB-7>APZAIG,qAO,YO0GW-10:" POS "\r\n"
           "YO0MOB-7>APZAIG,qAR,YO0GW-10:>local\r\n"
           "YO0MOB-7>APZAIG,qAR,YO0GW-10::YO0ABC   :ack17\r\n"
           "YO0MOB-7>APZAIG,qAR,YO0GW-10:" BINARY "\r\n"
           "YO0MOB-7>APZAIG,qAO,YO0GW-10:>queued at EOF\r\n");
    assert(step==8 && stats.is==IS_WAIT && stats.dropped==2 && stats.sessions==1);
    afsk_reset();
    assert(afsk_encode("YO0MOB-7",">offline",2000,300,50,play,NULL));
    assert(!queued && stats.dropped==3);
    int64_t start=tick_ms();
    unsigned accepted=stats.approved;
    on_poll=idle;
    server("verified, test\r\n:Orphan{19\r\n",1,LOGIN);
    assert(stats.sessions==2 && stats.approved==accepted && tick_ms()-start==120000);
    wrappers();
    boundaries();
    puts("PASS: binary PCM to verified socket, qAO/qAR, both copies, ACK, expiry, offline, session isolation, idle timeout");
    schedule();
    puts("PASS: 72 simulated hours, 144 positions, 144 status reports, 144 telemetry samples, 24 definitions");
}
