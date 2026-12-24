#include "gate.h"
#include "modem.h"
#include <stdio.h>
#include <string.h>

static bool alnum_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool ax_address(const char *s, size_t n)
{
    size_t i=0;
    while (i<n && alnum_ascii(s[i])) i++;
    if (!i || i>6) return false;
    if (i==n) return true;
    if (s[i++]!='-' || i==n || s[i]<'1' || s[i]>'9') return false;
    return i+1==n || (i+2==n && s[i]=='1' && s[i+1]>='0' && s[i+1]<='5');
}

bool station_id(const char *s)
{
    if (!ax_address(s,strlen(s))) return false;
    bool digit=false, letter=false;
    for (; *s && *s!='-'; ++s) {
        if (*s>='A') letter=true;
        else digit=true;
    }
    return digit && letter;
}

int login_result(const char *response, const char *call)
{
    char expected[40];
    if (!station_id(call)) return -2;
    int n=snprintf(expected,sizeof expected,"# logresp %s ",call);
    if (n<=0 || n>=(int)sizeof expected || strncmp(response,expected,n)) return -2;
    const char *word=response+n;
    if (!strncmp(word,"verified",8) && (word[8]==',' || !word[8])) return 1;
    if (!strncmp(word,"unverified",10) && (word[10]==',' || !word[10])) return -1;
    return -2;
}

// A binary AX.25 address has six shifted ASCII characters and an SSID octet.
static bool unpack(const uint8_t *a, char out[10])
{
    int n=0;
    for (int i=0; i<6; i++) {
        char c=a[i]>>1;
        if (a[i]&1) return false;
        if (c==' ') continue;
        if (n!=i || !alnum_ascii(c)) return false;
        out[n++]=c;
    }
    if (!n) return false;
    out[n]='\0';
    unsigned ssid=(a[6]>>1)&15;
    if (ssid) snprintf(out+n,10-n,"-%u",ssid);
    return true;
}

bool ax_header(const uint8_t *f,unsigned n,char out[112])
{
    if (n<14 || n>70 || n%7) return false;
    char ids[10][10];
    unsigned used=0;
    for (unsigned i=0;i<n;i+=7) {
        if (!unpack(f+i,ids[i/7])) return false;
        if (i>=14 && (f[i+6]&0x80)) used=i;
    }
    int h=snprintf(out,112,"%s>%s",ids[1],ids[0]);
    for (unsigned i=14;i<n;i+=7)
        h+=snprintf(out+h,112-h,",%s%s",ids[i/7],i==used?"*":"");
    return true;
}

static bool forbidden(const char *s, size_t len)
{
    const char *blocked[]={"TCPIP","TCPXX","NOGATE","RFONLY","I"};
    size_t base=0;
    while (base<len && s[base]!='-') base++;
    for (unsigned i=0; i<sizeof blocked/sizeof *blocked; i++)
        if (strlen(blocked[i])==base && !memcmp(s,blocked[i],base)) return true;
    return base==3 && !memcmp(s,"QA",2);
}

// Apply the same path rules to the RF header and any nested third-party headers.
static bool allowed(const char *s, size_t n)
{
    size_t i=0;
    unsigned count=0;
    while (i<n) {
        size_t start=i;
        while (i<n && s[i]!=',' && s[i]!='>') i++;
        size_t len=i-start;
        if (count>=2 && len && s[i-1]=='*') len--;
        if (!ax_address(s+start,len) || forbidden(s+start,len) || ++count>10) return false;
        if (i==n) break;
        if (s[i++]!=(count==1 ? '>' : ',') || i==n) return false;
    }
    return count>=2;
}

uint16_t ax25_crc(const uint8_t *f, size_t len)
{
    uint16_t crc=0xffff;
    for (size_t i=0; i<len; i++) {
        crc ^= f[i];
        for (int j=0; j<8; j++) crc=(crc>>1) ^ ((crc&1) ? 0x8408 : 0);
    }
    return crc;
}

const char *const rf_reasons[RF_REASONS]={"none","path","query","control","empty","own","length"};

static result_t block_rf(rf_meta_t *meta,rf_reason_t reason)
{
    if (meta) {
        meta->reason=reason;
        if (reason!=RF_QUERY) meta->query=false;
    }
    return BLOCKED;
}

result_t inspect_packet(const uint8_t *f, size_t len, const char *igate, char line[LINE_SIZE],
                        rf_meta_t *meta)
{
    if (len<19 || len>330) return NOT_UI;
    char ids[10][10], header[112];
    size_t pos=0, count=0, last_used=0;
    do {
        if (count==10 || pos+12>len || !unpack(f+pos,ids[count])) return NOT_UI;
        if (count>=2 && (f[pos+6]&0x80)) last_used=count;
        count++;
        pos+=7;
    } while (!(f[pos-1]&1));
    if (count<2 || f[pos]!=3 || f[pos+1]!=0xf0 || len-pos>260) return NOT_UI;
    if (ax25_crc(f,len)!=0xf0b8) return BAD_FCS;
    int h=snprintf(header,sizeof header,"%s>%s",ids[1],ids[0]);
    for (size_t i=2; i<count; i++)
        h+=snprintf(header+h,sizeof header-h,",%s%s",ids[i],i==last_used ? "*" : "");
    const char *head=header, *data=(const char *)f+pos+2;
    size_t n=len-pos-4;
    // The FCS covers the original bytes. Strip only trailing line delimiters for TNC2.
    while (n && (data[n-1]=='\r' || data[n-1]=='\n')) n--;
    if (meta) {
        const char *path=strchr(header,',');
        *meta=(rf_meta_t){.repeated=last_used!=0,.third=data[0]=='}',
                          .info=(const uint8_t *)data,.info_len=n};
        strcpy(meta->source,ids[1]);
        strcpy(meta->dest,ids[0]);
        if (path) strcpy(meta->path,path+1);
        for (size_t i=2;i<count;i++)
            if (!strcmp(ids[i],"TCPIP") || !strcmp(ids[i],"TCPXX")) meta->internet=true;
        const char *sep=memchr(data,':',n);
        if (meta->third && sep) {
            for (const char *p=data;sep-p>=6;p++)
                if (!memcmp(p,",TCPIP",6) || !memcmp(p,",TCPXX",6)) meta->internet=true;
        }
        meta->query=n==7 && !memcmp(data,"?IGATE?",7) && !meta->internet;
    }
    if (!station_id(igate)) return block_rf(meta,RF_BAD_HEADER);
    if (memchr(data,0,n) || memchr(data,'\r',n) || memchr(data,'\n',n))
        return block_rf(meta,RF_CONTROL);
    for (;;) {
        if (!allowed(head,h)) return block_rf(meta,RF_BAD_HEADER);
        if (!n) return block_rf(meta,RF_EMPTY);
        if (*data=='?') return block_rf(meta,RF_QUERY);
        if (head!=header && (size_t)h>strlen(igate) && head[strlen(igate)]=='>' &&
            !memcmp(head,igate,strlen(igate))) return block_rf(meta,RF_SELF);
        if (*data!='}') break;
        head=data+1;
        const char *end=memchr(head,':',n-1);
        if (!end) return block_rf(meta,RF_BAD_HEADER);
        h=(int)(end-head);
        n-=h+2;
        data=end+1;
    }
    int written=snprintf(line,LINE_SIZE,"%.*s,qAO,%s:%.*s\r\n",h,head,igate,(int)n,data);
    return written>0 && written<LINE_SIZE ? ELIGIBLE : block_rf(meta,RF_LENGTH);
}

result_t format_packet(const uint8_t *f, size_t len, const char *igate, char line[LINE_SIZE])
{
    return inspect_packet(f,len,igate,line,NULL);
}

// Only called on our own formatted lines. Ignore changing digipeater paths.
bool duplicate(const packet_t *p)
{
    static struct { char key[280]; uint32_t when; } recent[16];
    static unsigned cursor;
    const char *comma=strchr(p->line,','), *colon=strchr(p->line,':');
    if (!comma || !colon || comma>=colon) return true;
    char key[sizeof recent[0].key];
    int n=snprintf(key,sizeof key,"%.*s%s",(int)(comma-p->line),p->line,colon);
    if (n<0 || n>=(int)sizeof key) return true;
    for (unsigned i=0; i<16; i++) {
        if ((uint32_t)(p->when-recent[i].when)<30000 && !strcmp(key,recent[i].key))
            return true;
    }
    memcpy(recent[cursor].key,key,n+1);
    recent[cursor].when=p->when;
    cursor=(cursor+1)%16;
    return false;
}
