#include "beacon.h"
#include "gate.h"
#include <stdio.h>
#include <string.h>

static bool coordinate(const char *p, unsigned degrees)
{
    unsigned d=0;
    for (unsigned i=0; i<degrees; i++) {
        if (p[i]<'0' || p[i]>'9') return false;
        d=d*10+p[i]-'0';
    }
    const char *m=p+degrees;
    if (m[0]<'0' || m[0]>'5' || m[1]<'0' || m[1]>'9' || m[2]!='.' ||
        m[3]<'0' || m[3]>'9' || m[4]<'0' || m[4]>'9') return false;
    unsigned limit=degrees==2 ? 90 : 180;
    return (d<limit || (d==limit && !memcmp(m,"00.00",5))) &&
           strchr(degrees==2 ? "NS" : "EW",m[5])!=NULL;
}

bool make_position(char *out, const char *call, const char *spec)
{
    size_t n=strlen(call);
    if (!station_id(call) || strlen(spec)!=n+19 || strncmp(call,spec,n) ||
        spec[n]!=' ' || spec[n+9]!=' ') return false;
    const char *lat=spec+n+1, *lon=spec+n+10;
    if (!coordinate(lat,2) || !coordinate(lon,3)) return false;
    int len=snprintf(out,REPORT_LEN,"%s>APZAIG,TCPIP*:=%.8sR%.9s&"
                     "144.800MHz RX iGate ESP32-S3 AIOC\r\n",call,lat,lon);
    return len>0 && len<REPORT_LEN;
}

bool make_status(char *out, const char *call, int temp, int rssi, unsigned minutes,
                 bool audio, unsigned good, unsigned sent, unsigned errors)
{
    if (!station_id(call)) return false;
    char chip[15]="", wifi[16]="", text[96];
    if (temp>=-10 && temp<=80) snprintf(chip,sizeof chip,"Chip %dC ",temp);
    if (rssi<0 && rssi>=-127) snprintf(wifi,sizeof wifi,"WiFi %ddBm ",rssi);
    int len=snprintf(text,sizeof text,"%s%sUp %um USB %s RX %u IS %u Err %u",
                     chip,wifi,minutes,audio ? "on" : "off",good,sent,errors);
    if (len>62)
        len=snprintf(text,sizeof text,"%s%sUp %um USB %s RX %u",
                     chip,wifi,minutes,audio ? "on" : "off",good);
    if (len<=0 || len>62) return false;
    len=snprintf(out,REPORT_LEN,"%s>APZAIG,TCPIP*:>%s\r\n",call,text);
    return len>0 && len<REPORT_LEN;
}

// Monotonic time across TCP sessions avoids broadcasting again on each reconnect.
report_kind due(const schedule_t *s, int64_t now)
{
    if (now>=s->next_pos) return POSITION;
    if (s->next_status && now>=s->next_status) return BEACON_STATUS;
    return WAIT;
}

void reported(schedule_t *s, report_kind kind, int64_t now)
{
    if (kind==POSITION) {
        s->next_pos=now+1800000;
        s->next_status=now+15000;
    } else if (kind==BEACON_STATUS) s->next_status=0;
}

bool operational_position(char *out,const char *saved,bool transmit)
{
    const char *start=strstr(saved,":=");
    const char *label=strstr(saved," RX iGate");
    if (!start || !label || label<start+21 || start[10]!='R' || strlen(saved)>=REPORT_LEN)
        return false;
    strcpy(out,saved);
    if (transmit) {
        out[start-saved+10]='I';
        memcpy(out+(label-saved)+1,"2W",2);
    }
    return true;
}

bool telemetry_definition(char *out,const char *call,unsigned which)
{
    static const char *const description[]={
        "PARM.Chip,WiFi,RX,TX,Err,USB,TXon,RXlim,TXlim,Elim",
        "UNIT.degC,dBm,pkt,pkt,err,on,on,sat,sat,sat",
        "EQNS.0,1,-10,0,1,-127,0,1,0,0,1,0,0,1,0",
        "BITS.11111111,AIOCgate 30m"
    };
    if (which>=4 || !station_id(call)) return false;
    int n=snprintf(out,REPORT_LEN,"%s>APZAIG,TCPIP*::%-9s:%s\r\n",call,call,description[which]);
    return n>0 && n<REPORT_LEN;
}

bool telemetry_sample(char *out,const char *call,unsigned seq,int chip,int rssi,
                      unsigned rx,unsigned tx,unsigned err,bool usb,bool active)
{
    if (!station_id(call) || chip< -10 || chip>80 || rssi< -127 || rssi>=0) return false;
    int n=snprintf(out,REPORT_LEN,
        "%s>APZAIG,TCPIP*:T#%03u,%03d,%03d,%03u,%03u,%03u,%d%d%d%d%d000\r\n",
        call,seq%1000,chip+10,rssi+127,rx>255?255:rx,tx>255?255:tx,err>255?255:err,
        usb,active,rx>255,tx>255,err>255);
    return n>0 && n<REPORT_LEN;
}
