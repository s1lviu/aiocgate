#include "igate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

options_t options={.host={"rotate.aprs2.net","euro.aprs2.net"},.port={14580,14580},
                   .comment="ESP32-S3 AIOC"};

bool config_ok(const config_t *c)
{
    size_t ssid=strnlen(c->ssid,sizeof c->ssid);
    size_t psk=strnlen(c->password,sizeof c->password);
    if (!ssid || ssid>32 || psk<8 || psk>63) return false;
    return !c->call[0] || (!c->call[9] && station_id(c->call));
}

static bool hostname(const char *s)
{
    size_t n=strnlen(s,64);
    if (!n || n>=64 || s[0]=='-' || s[n-1]=='-' || s[n-1]=='.') return false;
    for (size_t i=0;i<n;i++) {
        char c=s[i];
        if (c=='.' && (!i || s[i-1]=='-' || s[i-1]=='.')) return false;
        if (c=='-' && i && s[i-1]=='.') return false;
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-",c)) return false;
    }
    return true;
}

static bool public_text(const char *s,size_t cap)
{
    if (strnlen(s,cap)==cap) return false;
    for (;*s;s++) if (*s<32 || *s>126 || *s=='|' || *s=='~' || *s=='{') return false;
    return true;
}

bool check_profile(const profile_t *p,char out[REPORT_LEN])
{
    const options_t *o=&p->opts;
    const config_t *c=&p->credentials;
    if (!config_ok(c) || !hostname(o->host[0]) || !o->port[0] || !o->port[1] ||
        (*o->host[1] && !hostname(o->host[1])) ||
        !public_text(o->model,sizeof o->model) || !public_text(o->comment,sizeof o->comment) ||
        strlen(o->model)+strlen(o->comment)>21 || o->digi>3 || o->kiss>2 || o->telemetry>1 ||
        (o->rf_minutes && (!*o->spec || o->rf_minutes<10 || o->rf_minutes>1440)) ||
        (!*c->call && (o->telemetry || o->digi || o->kiss==2 || *o->spec))) return false;
    *out=0;
    if (!*o->spec) return true;
    if (!memchr(o->spec,0,sizeof o->spec) || !make_position(out,c->call,o->spec)) return false;
    char *suffix=strstr(out," RX iGate ");
    if (!suffix) return false;
    suffix+=strlen(" RX iGate");
    int n=snprintf(suffix,REPORT_LEN-(suffix-out),"%s%s%s%s\r\n",*o->comment?" ":"",o->comment,
                   *o->model?" ":"",o->model);
    return n>0 && n<REPORT_LEN-(suffix-out);
}

static bool number(const char *s,unsigned max,unsigned *out)
{
    if (!*s || strlen(s)>5 || strspn(s,"0123456789")!=strlen(s)) return false;
    *out=(unsigned)atoi(s);
    return *out<=max;
}

// Keep the unused fourth field for clients with the previous settings layout.
bool parse_profile(char *text,profile_t *next)
{
    char *f[16];
    for (unsigned i=0;i<16;i++) {
        f[i]=text;
        char *end=strchr(text,'\n');
        if ((i==15)!=(end==NULL)) return false;
        if (end) { *end=0; text=end+1; }
        for (char *s=f[i];*s;s++) if ((unsigned char)*s<32) return false;
    }
    config_t *c=&next->credentials;
    options_t *o=&next->opts;
    *next=(profile_t){.credentials=config,.opts=options};
    if (*f[0] && strcmp(f[0],config.ssid) && !*f[1]) return false;
    memset(c->reserved,0,sizeof c->reserved);
    char *dst[]={c->ssid,c->password,c->call,o->model,o->comment,o->host[0],o->host[1]};
    size_t caps[]={sizeof c->ssid,sizeof c->password,sizeof c->call,
                   sizeof o->model,sizeof o->comment,sizeof o->host[0],sizeof o->host[1]};
    const unsigned indexes[]={0,1,2,6,7,8,10};
    for (unsigned i=0;i<sizeof indexes/sizeof *indexes;i++) {
        char *s=f[indexes[i]];
        if (strlen(s)>=caps[i]) return false;
        if (*s || i>=2) {
            memset(dst[i],0,caps[i]);
            strcpy(dst[i],s);
        }
    }
    unsigned a,b,t,m,d,k;
    if (!number(f[9],65535,&a) || !number(f[11],65535,&b) || !number(f[12],1,&t) ||
        !number(f[13],1440,&m) || !number(f[14],3,&d) || !number(f[15],2,&k)) return false;
    o->port[0]=a; o->port[1]=b; o->telemetry=t; o->rf_minutes=m; o->digi=d; o->kiss=k;
    o->spec[0]=0;
    if (*f[4] || *f[5]) {
        if (strlen(f[4])!=8 || strlen(f[5])!=9) return false;
        snprintf(o->spec,sizeof o->spec,"%s %s %s",c->call,f[4],f[5]);
    }
    char position_check[REPORT_LEN];
    return check_profile(next,position_check);
}
