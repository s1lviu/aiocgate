#include "route.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

const char *const reasons[DECISIONS]={
    "eligible","invalid","type","forbidden","own","nonlocal","online","sender-rf",
    "duplicate","expired","rate","unrelated","queue-full","channel","tx-off","history-full"
};

static bool fresh(int64_t then, int64_t now, int64_t duration)
{
    return then>0 && now>=then && now-then<duration;
}

void feed_lines(line_reader_t *r, const uint8_t *bytes, size_t n, line_fn handle, void *ctx)
{
    for (size_t i=0;i<n;i++) {
        unsigned c=bytes[i];
        if (c=='\n') {
            if (!r->discard && r->used>=2 && r->buf[r->used-1]=='\r') {
                r->buf[r->used-1]=0;
                if (r->buf[0]!='#') handle(r->buf,r->used-1,ctx);
            }
            r->used=0;
            r->discard=false;
        } else if (r->used>=LINE_SIZE-2 || (r->used && r->buf[r->used-1]=='\r'))
            r->discard=true;
        else if (!r->discard) r->buf[r->used++]=(char)c;
    }
}

static int digits(const char *p, unsigned n)
{
    int v=0;
    for (unsigned i=0;i<n;i++) {
        if (p[i]<'0' || p[i]>'9') return -1;
        v=v*10+p[i]-'0';
    }
    return v;
}

static bool coord(const char *p,unsigned width,double *value)
{
    int d=digits(p,width),m=digits(p+width,2),f=digits(p+width+3,2);
    char side=p[width+5];
    if (d<0 || m<0 || m>=60 || f<0 || p[width+2]!='.' ||
        !side || !strchr(width==2?"NS":"EW",side)) return false;
    double v=d+(100*m+f)/6000.0;
    if (v>(width==2?90:180)) return false;
    *value=(side=='W'||side=='S')?-v:v;
    return true;
}

bool parse_fix(const char *s, size_t n, double *lat, double *lon)
{
    if (!n) return false;
    size_t off=(*s=='!'||*s=='=') ? 1 : (*s=='/'||*s=='@') ? 8 : 0;
    if (!off || n<off+13) return false;
    if (off==8 && (digits(s+1,6)<0 || !(s[7]=='z'||s[7]=='h'||s[7]=='/'))) return false;
    s+=off;
    if (*s>='0' && *s<='9') {
        return n>=off+19 && s[8]>=33 && s[8]<=126 && s[18]>=33 && s[18]<=126 &&
               coord(s,2,lat) && coord(s+9,3,lon);
    }
    if (*s!='/' && *s!='\\' && !(*s>='A'&&*s<='Z') && !(*s>='a'&&*s<='j')) return false;
    if (s[9]<33 || s[9]>126) return false;
    unsigned a=0,b=0;
    for (unsigned i=1;i<=8;i++) {
        if (s[i]<33 || s[i]>123) return false;
        if (i<=4) a=a*91+s[i]-33;
        else b=b*91+s[i]-33;
    }
    *lat=90-a/380926.0;
    *lon=b/190463.0-180;
    return *lat>=-90 && *lon<=180;
}

// APRS 1.0.1, ch. 10. The six address characters are part of the position.
static bool mic_e(const char *dst,size_t len,const uint8_t *s,size_t n,double *lat,double *lon)
{
    if (len<6 || (len>6 && dst[6]!='-') || n<9 || s[1]<38 || s[2]<38 || s[2]>97 ||
        s[5]>125 || s[7]<33 || s[7]>126 ||
        !(s[8]=='/' || s[8]=='\\' || (s[8]>='A'&&s[8]<='Z') || (s[8]>='0'&&s[8]<='9')))
        return false;
    for (unsigned i=1;i<=6;i++) if (s[i]<28 || s[i]>127) return false;
    unsigned course=((s[5]-28)%10)*100+s[6]-28;
    if (course>360 && (course<400 || course>760)) return false;
    unsigned v=0;
    for (unsigned i=0;i<6;i++) {
        char c=dst[i];
        v*=10;
        if (c>='0' && c<='9') v+=c-'0';
        else if (c>='P' && c<='Y') v+=c-'P';
        else if (i<3 && c>='A' && c<='J') v+=c-'A';
        else return false; // K, L and Z indicate ambiguity. Do not invent a point.
    }
    if (v>900000 || v%10000>=6000) return false;
    int d=s[1]-28+(dst[4]>='P'?100:0);
    if (d>=190) d-=190;
    else if (d>=180) d-=80;
    *lat=(v/10000+v%10000/6000.0)*(dst[3]>='P'?1:-1);
    *lon=(d+(((s[2]-28)%60)*100+s[3]-28)/6000.0)*(dst[5]>='P'?-1:1);
    return true;
}

static bool gps_coord(const char *s,const char *side,unsigned width,double *value)
{
    size_t n=strlen(s);
    if (n<width+4 || n>width+10 || s[width+2]!='.' || strlen(side)!=1 ||
        !strchr(width==2?"NS":"EW",*side)) return false;
    int d=digits(s,width),m=digits(s+width,2);
    if (d<0 || m<0 || m>=60) return false;
    double minutes=m,place=0.1;
    for (size_t i=width+3;i<n;i++,place*=0.1) {
        if (s[i]<'0' || s[i]>'9') return false;
        minutes+=(s[i]-'0')*place;
    }
    double v=d+minutes/60;
    if (v>(width==2?90:180)) return false;
    *value=(*side=='W'||*side=='S')?-v:v;
    return true;
}

static bool nmea(const char *s,size_t n,double *lat,double *lon)
{
    if (n<26 || n>210 || s[6]!=',' || s[n-3]!='*' || (memcmp(s,"$GP",3) && memcmp(s,"$GN",3))) return false;
    char body[211],*field[16]={body};
    unsigned sum=0,count=1;
    for (size_t i=1;i<n-3;i++) {
        unsigned char c=s[i];
        if (c<32 || c>126 || c=='*' || c=='$') return false;
        sum^=c;
        body[i-1]=c;
        if (c==',') {
            if (count==16) return false;
            body[i-1]=0;
            field[count++]=body+i;
        }
    }
    body[n-4]=0;
    const char hex[]="0123456789ABCDEF";
    if (s[n-2]!=hex[sum>>4] || s[n-1]!=hex[sum&15] || count<12) return false;
    unsigned i;
    if (count<=14 && !strcmp(body+2,"RMC") && !strcmp(field[2],"A") &&
        (count<13 || !*field[12] || !strcmp(field[12],"A") || !strcmp(field[12],"D"))) i=3;
    else if (!strcmp(body+2,"GGA") && count==15 && strlen(field[6])==1 &&
             strchr("1245",*field[6])) i=2;
    else return false;
    return gps_coord(field[i],field[i+1],2,lat) && gps_coord(field[i+2],field[i+3],3,lon);
}

static bool position_fix(const char *dst,size_t len,const char *s,size_t n,double *lat,double *lon)
{
    if (!n) return false;
    if (*s=='\x60' || *s=='\'') return mic_e(dst,len,(const uint8_t *)s,n,lat,lon);
    if (*s=='$') return nmea(s,n,lat,lon);
    return parse_fix(s,n,lat,lon);
}

int distance_m(double lat, double lon, double n, double e)
{
    const double r=0.017453292519943295;
    double x=sin((n-lat)*r/2),y=sin((e-lon)*r/2);
    double h=x*x+cos(lat*r)*cos(n*r)*y*y;
    return (int)lround(12742000*asin(sqrt(fmin(1.0,fmax(0.0,h)))));
}

static const station_t *lookup(const route_t *r,const char *id)
{
    for (unsigned i=0;i<HEARD_MAX;i++)
        if (!strcmp(r->stations[i].call,id)) return &r->stations[i];
    return NULL;
}

static station_t *record(route_t *r,const char *id,int64_t now)
{
    station_t *s=r->stations;
    for (unsigned i=0;i<HEARD_MAX;i++) {
        station_t *p=r->stations+i;
        if (!strcmp(p->call,id)) { p->last=now; return p; }
        if (p->last<s->last) s=p;
    }
    // A missing recent sender would otherwise look safe to transmit to RF.
    if (fresh(s->last,now,LOCAL_MS)) r->overflow=now;
    *s=(station_t){.last=now};
    strcpy(s->call,id);
    return s;
}

decision_t locality(const route_t *r,const station_t *s,int64_t now)
{
    if (fresh(r->overflow,now,LOCAL_MS)) return HISTORY_FULL;
    if (!s || !fresh(s->direct,now,LOCAL_MS)) return NONLOCAL;
    return fresh(s->internet,now,LOCAL_MS) ? ON_INTERNET : ACCEPT;
}

unsigned local_count(const route_t *r,int64_t now)
{
    unsigned count=0;
    for (unsigned i=0;i<HEARD_MAX;i++) count+=locality(r,r->stations+i,now)==ACCEPT;
    return count;
}

bool observe_rf(route_t *r,const rf_meta_t *m,bool accepted,int64_t now)
{
    if (!ax_address(m->source,strlen(m->source))) return false;
    station_t *s=record(r,m->source,now);
    s->count++;
    s->heard=now;
    strcpy(s->path,m->path);
    if (m->internet) s->internet=now;
    // Only the outer AX.25 sender was heard over the air, never the encapsulated source.
    if (!m->internet || m->third) s->rf=now;
    if (m->third || m->internet || !accepted || !station_id(m->source)) return false;
    if (m->repeated) s->repeated=now;
    else s->direct=now;
    double a,b;
    if (position_fix(m->dest,strlen(m->dest),(const char *)m->info,m->info_len,&a,&b)) {
        s->lat=a;
        s->lon=b;
        s->fix=now;
    } else if (m->info_len && m->info[0] && strchr("!=/@\x60'",m->info[0])) s->fix=0;
    else if (m->info_len>=7 && m->info[0]=='$' &&
             (!memcmp(m->info+3,"RMC,",4) || !memcmp(m->info+3,"GGA,",4))) s->fix=0;
    return !m->repeated && locality(r,s,now)==ACCEPT;
}

static int pending(const route_t *r,const char *sender,int64_t now)
{
    for (unsigned i=0;i<8;i++)
        if (fresh(r->pending[i].after,now,ASSOCIATED_MS) &&
            !strcmp(sender,r->pending[i].from)) return (int)i;
    return -1;
}

decision_t recheck(const route_t *r,const job_t *j,int64_t now)
{
    if (!j->info_len || j->info_len>INFO_MAX) return MALFORMED;
    if (!fresh(j->at,now,QUEUE_MS)) return OLD;
    if (j->kind!=MESSAGE && j->kind!=ASSOCIATED) {
        if (fresh(r->overflow,now,LOCAL_MS)) return HISTORY_FULL;
        if (j->kind==CAPABILITY && fresh(r->query,now,300000)) return REPEAT;
    } else {
        const station_t *dst=lookup(r,j->to),*src=lookup(r,j->from);
        decision_t target=locality(r,dst,now);
        if (target!=ACCEPT) return target;
        if (src && fresh(src->rf,now,LOCAL_MS)) return HEARD_SENDER;
        if (j->kind==ASSOCIATED) {
            int p=pending(r,j->from,now);
            if (p<0 || strcmp(r->pending[p].to,j->to) || j->at<r->pending[p].after)
                return NO_POSITION;
        }
    }
    unsigned minute=0,window=0;
    for (unsigned i=0;i<8;i++) {
        int64_t t=r->recent[i].at;
        minute+=fresh(t,now,60000);
        window+=fresh(t,now,300000);
        if (fresh(t,now,j->kind==DIGI?30000:5000) && r->recent[i].len==j->info_len &&
            !memcmp(r->recent[i].info,j->info,j->info_len) &&
            (j->kind!=DIGI || (!strcmp(r->recent[i].from,j->from) &&
                               !strcmp(r->recent[i].to,j->to)))) return REPEAT;
    }
    return minute>=3 || window>=8 ? LIMIT : ACCEPT;
}

void tx_started(route_t *r,const job_t *j,int64_t now)
{
    unsigned i=r->next++%8;
    r->recent[i].at=now;
    r->recent[i].len=j->info_len;
    memcpy(r->recent[i].info,j->info,j->info_len);
    strcpy(r->recent[i].from,j->from);
    strcpy(r->recent[i].to,j->to);
    if (j->kind==CAPABILITY) r->query=now;
}

void tx_delivered(route_t *r,const job_t *j,int64_t now)
{
    int i=pending(r,j->from,now);
    if (j->kind==MESSAGE) {
        r->messages++;
        if (i<0) i=(int)(r->npos++%8);
        strcpy(r->pending[i].from,j->from);
        strcpy(r->pending[i].to,j->to);
        r->pending[i].after=now;
    } else if (j->kind==ASSOCIATED && i>=0) r->pending[i].after=0;
}

decision_t query_job(route_t *r,const rf_meta_t *m,int64_t now,job_t *j)
{
    if (!m->query || m->repeated || m->internet || m->third || !station_id(m->source))
        return PROHIBITED;
    *j=(job_t){.at=now,.kind=CAPABILITY};
    j->info_len=snprintf(j->info,sizeof j->info,"<IGATE,MSG_CNT=%u,LOC_CNT=%u",r->messages,local_count(r,now));
    return recheck(r,j,now);
}

static bool field(const char *p,size_t n,const char *key)
{
    size_t k=strlen(key);
    return n>=k && !strncasecmp(p,key,k) && (n==k || p[k]=='-' || p[k]=='*');
}

static bool prohibited(const char *p,size_t n)
{
    return field(p,n,"TCPXX") || field(p,n,"RFONLY") || field(p,n,"NOGATE") || field(p,n,"I");
}

// APRS-IS may use an alphanumeric SSID inside the third-party envelope.
static bool is_source(const char *s)
{
    const char *chars="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    size_t base=strspn(s,chars);
    if (base<3) return false;
    if (!s[base]) return true;
    if (s[base]!='-') return false;
    const char *ssid=s+base+1;
    size_t n=strspn(ssid,chars);
    return n>=1 && n<=2 && !ssid[n] && strcmp(ssid,"0");
}

decision_t prepare_job(route_t *r,const char *line,size_t size,const char *own,int64_t now,job_t *j)
{
    if (size>510 || !station_id(own) || memchr(line,'\r',size) || memchr(line,'\n',size))
        return MALFORMED;
    const char *colon=memchr(line,':',size);
    if (!colon || colon+1==line+size || memchr(line,0,colon-line)) return MALFORMED;
    const char *gt=memchr(line,'>',colon-line);
    if (!gt || gt-line>9) return MALFORMED;
    *j=(job_t){.at=now};
    memcpy(j->from,line,gt-line);
    if (!is_source(j->from)) return MALFORMED;
    if (!strcmp(j->from,own)) return SELF;
    const char *dest=gt+1,*p=memchr(dest,',',colon-dest);
    if (!p || !ax_address(dest,p-dest)) return MALFORMED;
    int destlen=(int)(p-dest);
    bool direct=false,q=false;
    bool blocked=prohibited(line,gt-line) || prohibited(dest,destlen) ||
                 field(line,gt-line,"TCPIP") || field(dest,destlen,"TCPIP");
    while (p<colon) {
        const char *start=++p;
        while (p<colon && *p!=',') {
            char c=*p++;
            if (!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='-'||c=='*'))
                return MALFORMED;
        }
        size_t n=p-start;
        if (!n || n>16) return MALFORMED;
        if (prohibited(start,n)) blocked=true;
        if (field(start,n,"TCPIP") || field(start,n,"TCPXX")) direct=true;
        if (*start=='q') {
            if (q || n!=3 || start[1]!='A' || p==colon) return PROHIBITED;
            if (!strchr("CRrOoSU",start[2])) blocked=true;
            if (start[2]=='C' || start[2]=='U') direct=true;
            q=true;
        }
        if (start[n-1]=='*') n--;
        if (!n || memchr(start,'*',n)) return MALFORMED;
        if (n==strlen(own) && !strncasecmp(start,own,n)) blocked=true;
    }
    if (direct) record(r,j->from,now)->internet=now;
    if (blocked || !q) return PROHIBITED;
    const char *data=colon+1;
    size_t n=size-(size_t)(data-line);
    if (*data==':') {
        if (n<12 || data[10]!=':' || memchr(data+1,0,9)) return MALFORMED;
        memcpy(j->to,data+1,9);
        for (int i=8;i>=0 && j->to[i]==' ';i--) j->to[i]=0;
        if (!station_id(j->to) || !strncmp(j->to,"BLN",3) || !strncmp(j->to,"NWS",3) ||
            !strcmp(j->to,j->from)) return PROHIBITED;
        if (n>11+74 || (n>=16 && (!memcmp(data+11,"PARM.",5) || !memcmp(data+11,"UNIT.",5) ||
            !memcmp(data+11,"EQNS.",5) || !memcmp(data+11,"BITS.",5)))) return UNSUPPORTED;
        if (!strcmp(j->to,own)) {
            if (memchr(data,0,n)) return MALFORMED;
            j->kind=PERSONAL;
            memcpy(j->info,data,n);
            j->info_len=n;
            return ACCEPT;
        }
        j->kind=MESSAGE;
    } else {
        double a,b;
        if (!position_fix(dest,destlen,data,n,&a,&b)) return UNSUPPORTED;
        int i=pending(r,j->from,now);
        if (i<0) return NO_POSITION;
        j->kind=ASSOCIATED;
        strcpy(j->to,r->pending[i].to);
    }
    int prefix=snprintf(j->info,sizeof j->info,"}%s>%.*s,TCPIP,%s*:",j->from,destlen,dest,own);
    if (prefix<=0 || prefix+n>INFO_MAX) return MALFORMED;
    memcpy(j->info+prefix,data,n);
    j->info_len=prefix+n;
    return recheck(r,j,now);
}
