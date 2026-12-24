#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "gate.h"
#include "beacon.h"
#include "version.h"
#include "modem.h"

static void check(const char *reply, int expected)
{
    int fd[2];
    assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    assert(send_text(fd[1],"# local test server\r\n"));
    assert(send_text(fd[1],reply));
    shutdown(fd[1],SHUT_WR);
    assert(login_is(fd[0],"YO0XYZ-10")==expected);
    shutdown(fd[0],SHUT_WR);
    char got[150]={0};
    assert(read(fd[1],got,sizeof got-1)>0);
    assert(!strcmp(got,"user YO0XYZ-10 pass 17327 vers AIOCgate host\r\n"));
    close(fd[0]);
    close(fd[1]);
}

int main(void)
{
    assert(release_code("2.0.0-beta.2")>release_code("2.0.0-beta.1"));
    assert(release_code("2.0.0")>release_code("2.0.0-beta.99"));
    assert(release_code("2.1.0-beta.1")>release_code("2.0.99"));
    assert(release_code("2.0.0-b")<0 && release_code("12.0.1000")<0);
    unsigned v[4];
    assert(parse_tuning("SET 2000 300 50 1250",v) && v[0]==2000 && v[3]==1250);
    assert(parse_tuning("SET 100 60 10 1",v) && parse_tuning("SET 24000 700 200 4000",v));
    assert(!parse_tuning("SET 24001 700 200 4000",v) && !parse_tuning("SET 24000 700 200 0",v));
    assert(!parse_tuning("SET 2000 300 50 +12",v) && !parse_tuning("SET 2000300501234",v));
    assert(!parse_tuning("SET 2000 300 50 12 ",v) && !parse_tuning("SET 2000 300 50",v));
    char msg[REPORT_LEN];
    assert(make_position(msg,"YO0XYZ-10","YO0XYZ-10 4500.12N 02524.56E"));
    assert(!strcmp(msg,"YO0XYZ-10>APZAIG,TCPIP*:=4500.12NR02524.56E&144.800MHz RX iGate ESP32-S3 AIOC\r\n"));
    assert(strlen(strchr(msg,'&')+1)<=43+2);
    char alt[REPORT_LEN];
    assert(operational_position(alt,msg,true));
    assert(strstr(alt,"4500.12NI02524.56E&144.800MHz 2W iGate"));
    assert(operational_position(alt,msg,false) && !strcmp(alt,msg));
    for (unsigned i=0;i<4;i++) {
        assert(telemetry_definition(alt,"YO0XYZ-7",i));
        assert(strstr(alt,"::YO0XYZ-7 :"));
    }
    assert(!telemetry_definition(alt,"YO0XYZ-7",4));
    assert(telemetry_sample(alt,"YO0XYZ-7",1001,32,-48,300,4,0,true,false));
    assert(strstr(alt,":T#001,042,079,255,004,000,10100000\r\n"));
    assert(!telemetry_sample(alt,"YO0XYZ-7",0,-999,-55,0,0,0,false,false));
    assert(make_position(msg,"YO0XYZ","YO0XYZ 9000.00S 18000.00W"));
    assert(!make_position(msg,"YO0XYZ","YO0XYZ 9000.01S 18000.00W"));
    assert(!make_position(msg,"YO0XYZ","YO0XYZ 4500.12N 02560.56E"));
    assert(!make_position(msg,"YO0XYZ","YO0XYZ 4500.12N 02524.56E\n"));
    assert(!make_position(msg,"YO0XYZ","YO0ABC 4500.12N 02524.56E"));
    assert(make_status(msg,"YO0XYZ-10",41,-66,12,true,1,1,0));
    assert(!strcmp(msg,"YO0XYZ-10>APZAIG,TCPIP*:>Chip 41C WiFi -66dBm Up 12m USB on RX 1 IS 1 Err 0\r\n"));
    assert(make_status(msg,"YO0XYZ-10",-999,0,12,false,0,0,0));
    assert(!strstr(msg,"Chip") && !strstr(msg,"WiFi") && strstr(msg,"USB off"));
    assert(make_status(msg,"YO0XYZ-10",-10,-127,UINT32_MAX,false,UINT32_MAX,UINT32_MAX,UINT32_MAX));
    assert(strlen(strstr(msg,":>")+2)<=62+2);
    schedule_t s={0};
    int64_t t=UINT32_MAX-400;
    assert(due(&s,t)==POSITION);
    reported(&s,POSITION,t);
    assert(due(&s,t+14999)==WAIT && due(&s,t+15000)==BEACON_STATUS);
    reported(&s,BEACON_STATUS,t+15000);
    assert(due(&s,t+1799999)==WAIT && due(&s,t+1800000)==POSITION);
    check("# logresp YO0XYZ-10 verified, server LOCAL\r\n",1);
    check("# notice\r\n# logresp YO0XYZ-10 verified, server LOCAL\r\n",1);
    check("# logresp YO0XYZ-10 unverified, server LOCAL\r\n",-1);
    check("# logresp YO0XYZ-10 verifiedXXX\r\n",-2);
    check("# logresp YO0XYZ-11 verified, server LOCAL\r\n",-2);
    check("# logresp YO0XYZ-10 verified",0);
    assert(!station_id("YO0XYZ-0") && !station_id("YO0XYZ-16"));
    assert(!station_id("YO0XYZ\n") && !station_id("YO0XYZ-10 extra"));
    assert(station_id("YO0XYZ") && station_id("YO0XYZ-15"));
    packet_t p={.when=123, .line="A1A>APRS,WIDE1-1,qAO,YO0XYZ-10:>Test\r\n"};
    assert(!duplicate(&p));
    strcpy(p.line,"A1A>APRS,WIDE2-1,qAO,YO0XYZ-10:>Test\r\n");
    p.when+=29999;
    assert(duplicate(&p));
    p.when++;
    assert(!duplicate(&p));
    strcpy(p.line,"A1A>APRS,WIDE2-1,qAO,YO0XYZ-10:>Other\r\n");
    assert(!duplicate(&p));
    puts("PASS: position, status, timing, verified, refused, truncated, station ID, duplicate window");
}
