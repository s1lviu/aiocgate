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

static bool forbidden(const char *s, size_t len,rf_meta_t *meta)
{
    size_t base=0;
    while (base<len && s[base]!='-') base++;
    if (base==5 && (!memcmp(s,"TCPIP",5) || !memcmp(s,"TCPXX",5))) {
        if (meta) meta->internet=true;
        return true;
    }
    return (base==6 && (!memcmp(s,"NOGATE",6) || !memcmp(s,"RFONLY",6))) ||
           (base==1 && *s=='I') || (base==3 && !memcmp(s,"QA",2));
}

// Apply the same path rules to the RF header and any nested third-party headers.
static bool allowed(const char *s, size_t n,rf_meta_t *meta)
{
    size_t i=0;
    unsigned count=0;
    bool blocked=false;
    while (i<n) {
        size_t start=i;
        while (i<n && s[i]!=',' && s[i]!='>') i++;
        size_t len=i-start;
        if (count>=2 && len && s[i-1]=='*') len--;
        // Keep scanning for internet markers even if an inner SSID isn't valid on AX.25.
        if (forbidden(s+start,len,meta) || !ax_address(s+start,len)) blocked=true;
        if (++count>10) return false;
        if (i==n) break;
        if (s[i++]!=(count==1 ? '>' : ',') || i==n) return false;
    }
    return !blocked && count>=2;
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

const char *const rf_reasons[RF_REASONS]={"none","path","query","empty","own","length"};

static result_t block_rf(rf_meta_t *meta,rf_reason_t reason)
{
    if (meta) {
        meta->reason=reason;
        if (reason!=RF_QUERY) meta->query=false;
    }
    return BLOCKED;
}

result_t inspect_packet(const uint8_t *f, size_t len, const char *igate, packet_t *packet,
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
    // APRS-IS carries one line. AX.25 digipeating retains the entire information field.
    size_t raw_len=len-pos-4,n=0;
    while (n<raw_len && data[n]!='\r' && data[n]!='\n') n++;
    if (meta) {
        const char *path=strchr(header,',');
        *meta=(rf_meta_t){.repeated=last_used!=0,.third=data[0]=='}',
                          .info=(const uint8_t *)data,.info_len=n,.raw_len=raw_len};
        strcpy(meta->source,ids[1]);
        strcpy(meta->dest,ids[0]);
        if (path) strcpy(meta->path,path+1);
        size_t tail=n;
        while (tail<raw_len && (data[tail]=='\r' || data[tail]=='\n')) tail++;
        meta->multiline=tail<raw_len;
        meta->query=!meta->multiline && n==7 && !memcmp(data,"?IGATE?",7);
    }
    if (!station_id(igate)) return block_rf(meta,RF_BAD_HEADER);
    for (;;) {
        if (!allowed(head,h,meta)) return block_rf(meta,RF_BAD_HEADER);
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
    if (packet) {
        int prefix=snprintf(packet->line,LINE_SIZE,"%.*s,qAO,%s:",h,head,igate);
        if (prefix<=0 || prefix+n+2>=LINE_SIZE) return block_rf(meta,RF_LENGTH);
        if (meta) meta->q_index=h+3;
        memcpy(packet->line+prefix,data,n);
        memcpy(packet->line+prefix+n,"\r\n",3);
        packet->len=prefix+n+2;
    }
    return ELIGIBLE;
}
