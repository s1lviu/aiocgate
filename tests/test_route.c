#include "route.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static unsigned lines;
static void check_line(const char *s,size_t size,void *ctx)
{
    size_t *len=ctx;
    assert(size==*len);
    if (lines==2) assert(!memcmp(s,"b\0d",3));
    lines++;
}

static route_t state;
static const char own[]="YO0GW-10";
#define MSG "YO0AA>APRS,TCPIP*,qAC,TEST::YO0XYZ-7 :Hello{01"
#define PREP(x) prepare_job(&state,x,sizeof(x)-1,own,t,&j)
#define RMC "$GPRMC,101530,A,4501.6500,N,02530.00,E,0.0,0.0,011123,,,A*71"
#define GGA "$GPGGA,101530,4501.65,S,02530.00,W,1,09,1.5,123.0,M,10,M,,*5E"
#define MICE "\x60" "5:\x1c\x1c\x1c\x1c>/"

static void check_positions(void)
{
    route_t r={0};
    rf_meta_t m={.source="YO0MOB-7",.dest="450Q65-2"};
    station_t *s=r.stations;
    int64_t t=42;
    #define HEAR(x) do { m.info=(const uint8_t *)(x); m.info_len=sizeof(x)-1; \
                         assert(observe_rf(&r,&m,true,++t)); } while (0)
    HEAR(MICE);
    assert(s->fix==t && fabs(s->lat-45.0275)<1e-8 && s->lon==25.5);
    HEAR(">status");
    assert(s->fix==t-1);
    strcpy(m.dest,"450Q6Z");
    HEAR(MICE);
    assert(!s->fix);
    strcpy(m.dest,"450QP5");
    HEAR("'v:\x1c\x1c\x1c\x1c>/");
    assert(s->fix==t && s->lon==0.5);
    HEAR("\x60" "l:\x1c\x1c\x1c\x1c>/");
    assert(s->fix==t && s->lon==100.5);
    HEAR("\x60" "5:\x1c\x1c\x1c\x1c>");
    assert(!s->fix);
    HEAR(RMC);
    assert(s->fix==t && fabs(s->lat-45.0275)<1e-8 && s->lon==25.5);
    HEAR("$GPRMC,101530,V,4501.6500,N,02530.00,E,0.0,0.0,011123,,,A*66");
    assert(!s->fix);
    HEAR(GGA);
    assert(s->fix==t && fabs(s->lat+45.0275)<1e-8 && s->lon==-25.5);
    HEAR("$GPGGA,101530,4501.65,S,02530.00,W,0,09,1.5,123.0,M,10,M,,*5F");
    assert(!s->fix);
    HEAR("$GPGGA,101530,4560.65,S,02530.00,W,1,09,1.5,123.0,M,10,M,,*59");
    assert(!s->fix);
    HEAR(RMC "0");
    assert(!s->fix);
    HEAR("$GPRMC,101530,A,4501.6500,N,02530.00,E,0.0,0.0,011123,,,A*72");
    assert(!s->fix);
    #undef HEAR
}

int main(void)
{
    check_positions();
    int64_t t=UINT32_MAX-3;
    job_t j;
    line_reader_t rx={0};
    const uint8_t input[]="# hi\r\nabc\r\ndef\r\nb\0d\r\nabc\rjunk\r\nabc\n";
    size_t n=3;
    for (size_t i=0;i<sizeof(input)-1;i++) feed_lines(&rx,input+i,1,check_line,&n);
    assert(lines==3);
    uint8_t huge[1200];
    memset(huge,'x',sizeof huge);
    memcpy(huge+688,"\r\n",2);
    memcpy(huge+1198,"\r\n",2);
    n=508;
    feed_lines(&rx,huge,sizeof huge,check_line,&n);
    assert(lines==4);
    memset(huge,'a',510);
    memcpy(huge+510,"\r\n",2);
    n=510;
    feed_lines(&rx,huge,512,check_line,&n);
    assert(lines==5);
    rf_meta_t m={.source="YO0XYZ-7",.path="WIDE1-1",.repeated=true,
                 .info=(const uint8_t *)"!4500.00N/02500.00E>",.info_len=20};
    assert(PREP(MSG)==NONLOCAL);
    assert(!observe_rf(&state,&m,true,t));
    assert(PREP(MSG)==NONLOCAL);
    station_t *mobile=state.stations+1;
    assert(!strcmp(mobile->call,m.source) && mobile->repeated==t && !mobile->direct);
    assert(locality(&state,mobile,t)==NONLOCAL);
    t+=1000;
    m.repeated=false;
    m.third=true;
    assert(!observe_rf(&state,&m,true,t));
    assert(PREP(MSG)==NONLOCAL);
    m.third=false;
    assert(observe_rf(&state,&m,true,t));
    assert(local_count(&state,t)==1);
    assert(mobile->direct==t && mobile->repeated==t-1000 && locality(&state,mobile,t)==ACCEPT);
    m.repeated=true;
    t+=3500;
    assert(!observe_rf(&state,&m,true,t));
    assert(mobile->direct==t-3500 && mobile->repeated==t && locality(&state,mobile,t)==ACCEPT);
    m.repeated=false;
    assert(distance_m(45,25,45,25)==0 && distance_m(45,25,46,25)==111195);
    double a,b;
    assert(parse_fix((const char *)m.info,m.info_len,&a,&b) && a==45 && b==25);
    assert(!parse_fix("!4560.00N/02500.00E>",20,&a,&b));
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::YO0XYZ-8 :Hello")==NONLOCAL);
    assert(PREP("YO0AA>APRS,TCPXX*,qAX,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,NOGATE,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,RFONLY,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,nogate*,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,RFONLY-1*,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,TCPXX*,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,I,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>NOGATE,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("TCPXX>APRS,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA-AAA>APRS,qAR,X::YO0XYZ-7 :Hello")==MALFORMED);
    assert(PREP("YO0AA>APRS,qAR,X:}YO0BB>APRS::YO0XYZ-7 :Hello")==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,\0NOGATE,qAR,X::YO0XYZ-7 :Hello")==MALFORMED);
    assert(PREP("YO0AA>APRS,qAR,TEST::YO0XYZ-7\0:Hello")==MALFORMED);
    assert(PREP("YO0AA>APRS,qAR,TEST::YO0GW-10 :ack17\0more")==MALFORMED);
    assert(PREP("YO0AA-IS>APRS,TCPIP*,qAC,X::YO0XYZ-7 :Hello")==ACCEPT);
    assert(!strcmp(j.info,"}YO0AA-IS>APRS,TCPIP,YO0GW-10*::YO0XYZ-7 :Hello"));
    assert(PREP("YO0AA>APRS,qAR,YO0GW-10::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0GW-10>APRS,TCPIP*,qAC,X::YO0XYZ-7 :Hello")==SELF);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::BLN1     :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::YO0XYZ-7 :BITS.00000000")==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:?IGATE?")==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,qAR,X:!4500.00N/02500.00E>")==NO_POSITION);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::YO0XYZ-7 :ack01")==ACCEPT);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::YO0XYZ-7 :rej01")==ACCEPT);
    assert(PREP("YO0AA>APRS,YO0GW-10*,qAR,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,YO**1,qAR,X::YO0XYZ-7 :Hello")==MALFORMED);
    assert(PREP("YO0AA>APRS,qAZ,X::YO0XYZ-7 :Hello")==PROHIBITED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X::YO0XYZ-7 :Hello\r\n")==MALFORMED);
    assert(PREP(MSG)==ACCEPT);
    assert(!strcmp(j.info,"}YO0AA>APRS,TCPIP,YO0GW-10*::YO0XYZ-7 :Hello{01"));
    assert(recheck(&state,&j,t+QUEUE_MS)==OLD);
    tx_started(&state,&j,t);
    tx_delivered(&state,&j,t);
    t+=5;
    assert(PREP(MSG)==REPEAT);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:!4500.00N\0" "02500.00E>")==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:!4500.00N/02500.00E\0")==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:!4500.00N/02500.00E>")==ACCEPT);
    tx_started(&state,&j,t);
    tx_delivered(&state,&j,t);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:!4500.00N/02500.00E>")==NO_POSITION);
    t+=5000;
    assert(PREP(MSG)==ACCEPT);
    tx_started(&state,&j,t);
    assert(PREP("YO0AA>APRS,qAR,X::YO0XYZ-7 :ack01")==LIMIT);
    t+=60001;
    m.query=true;
    assert(query_job(&state,&m,t,&j)==ACCEPT);
    assert(!strcmp(j.info,"<IGATE,MSG_CNT=1,LOC_CNT=1"));
    tx_started(&state,&j,t);
    assert(query_job(&state,&m,t,&j)==REPEAT);
    assert(PREP(MSG)==ACCEPT);
    assert(PREP("YO0XYZ-7>APRS,TCPIP*,qAC,X:>online")==UNSUPPORTED);
    assert(PREP(MSG)==ON_INTERNET && locality(&state,mobile,t)==ON_INTERNET);
    t+=LOCAL_MS;
    assert(PREP(MSG)==NONLOCAL);
    assert(observe_rf(&state,&m,true,t));
    strcpy(m.source,"YO0AA");
    observe_rf(&state,&m,true,t);
    assert(PREP(MSG)==HEARD_SENDER);
    for (unsigned i=0;i<HEARD_MAX;i++) {
        snprintf(m.source,sizeof m.source,"Y%03uA",i);
        observe_rf(&state,&m,true,t+i);
    }
    t+=100;
    assert(PREP(MSG)==HISTORY_FULL && local_count(&state,t)==0 && locality(&state,state.stations,t)==HISTORY_FULL);
    memset(&state,0,sizeof state);
    m=(rf_meta_t){.source="YO0XYZ-7"};
    assert(observe_rf(&state,&m,true,t));
    assert(PREP(MSG)==ACCEPT);
    tx_delivered(&state,&j,t);
    t+=120000;
    assert(PREP("YO0AA>450Q65-2,TCPIP*,qAC,X:" MICE)==ACCEPT);
    assert(!strcmp(j.info,"}YO0AA>450Q65-2,TCPIP,YO0GW-10*:" MICE));
    const char expected[]="}YO0AA>450Q65-2,TCPIP,YO0GW-10*:" MICE "\0\xff  ";
    assert(PREP("YO0AA>450Q65-2,TCPIP*,qAC,X:" MICE "\0\xff  ")==ACCEPT);
    assert(j.info_len==sizeof expected-1 && !memcmp(j.info,expected,j.info_len));
    assert(PREP("YO0AA>450Q65,TCPIP*,qAC,X:" MICE "\x01")==ACCEPT);
    assert(PREP("YO0AA>450Q65,TCPIP*,qAC,X:'5:3333>/")==ACCEPT);
    assert(PREP("YO0AA>450Q65,TCPIP*,qAC,X:\x60" "5:\r333>/")==MALFORMED);
    assert(PREP("YO0AA>450Q6Z,TCPIP*,qAC,X:" MICE)==UNSUPPORTED);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:" RMC)==ACCEPT);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:" GGA)==ACCEPT);
    assert(PREP("YO0AA>APRS,TCPIP*,qAC,X:!4500.00N/02500.00E>")==ACCEPT);
    tx_delivered(&state,&j,t);
    assert(PREP("YO0XYZ-7>APRS,qAC,X:>online")==UNSUPPORTED);
    assert(PREP(MSG)==ON_INTERNET);
    memset(&state,0,sizeof state);
    assert(observe_rf(&state,&m,true,t));
    assert(PREP(MSG)==ACCEPT);
    job_t queued=j;
    assert(PREP("YO0XYZ-7>APRS,TCPXX*,qAX,X:>online")==PROHIBITED);
    assert(recheck(&state,&queued,t+1)==ON_INTERNET);
    memset(&state,0,sizeof state);
    assert(observe_rf(&state,&m,true,t));
    rf_meta_t service={.source="WXBOT"};
    assert(!observe_rf(&state,&service,true,t));
    assert(PREP("WXBOT>APRS,TCPIP*,qAC,X::YO0XYZ-7 :Forecast")==HEARD_SENDER);
    rf_meta_t gate={.source="YO0GW-1",.third=true,.internet=true};
    assert(!observe_rf(&state,&gate,false,t));
    assert(PREP("YO0GW-1>APRS,TCPIP*,qAC,X::YO0XYZ-7 :Hello")==HEARD_SENDER);
    assert(PREP(MSG)==ACCEPT);
    memset(&state,0,sizeof state);
    assert(observe_rf(&state,&m,true,t));
    for (unsigned i=0;i<8;i++) {
        assert(PREP(MSG)==ACCEPT);
        tx_started(&state,&j,t);
        t+=22000;
    }
    assert(PREP(MSG)==LIMIT);
    t+=300000;
    assert(PREP(MSG)==ACCEPT);
    puts("PASS: Mic-E, RMC, GGA, invalid fixes, lines, third-party, distance, SSID, sender, expiry, duplicate, paths, query, ACK, REJ, rate, overflow");
}
