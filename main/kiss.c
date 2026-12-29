#include "kiss.h"
#include <string.h>

enum { END=0xc0, ESC=0xdb, TFEND=0xdc, TFESC=0xdd };

unsigned kiss_encode(const uint8_t *frame,unsigned n,uint8_t out[KISS_MAX])
{
    if (!n || n>AX_MAX) return 0;
    out[0]=END;
    out[1]=0;
    unsigned k=2;
    for (unsigned i=0;i<n;i++) {
        unsigned b=frame[i];
        if (b==END || b==ESC) {
            out[k++]=ESC;
            b=b==END?TFEND:TFESC;
        }
        out[k++]=b;
    }
    out[k++]=END;
    return k;
}

void kiss_feed(kiss_reader_t *r,const uint8_t *p,unsigned n,void (*receive)(const uint8_t *,unsigned))
{
    for (unsigned i=0;i<n;i++) {
        unsigned b=p[i];
        if (b==END) {
            if (r->started && !r->escape && r->used>1 && !r->bytes[0])
                receive(r->bytes+1,r->used-1);
            r->started=true;
            r->escape=false;
            r->used=0;
        } else if (r->started) {
            if (r->used>=sizeof r->bytes) { r->started=false; continue; }
            if (r->escape) {
                if (b!=TFEND && b!=TFESC) { r->started=false; continue; }
                b=b==TFEND?END:ESC;
                r->escape=false;
            } else if (b==ESC) { r->escape=true; continue; }
            r->bytes[r->used++]=b;
        }
    }
}

static void copy_frame(const uint8_t *f,const rf_meta_t *m,job_t *j,tx_kind kind)
{
    *j=(job_t){.kind=kind,.addr_len=(uint8_t)(m->info-f-2),.info_len=m->raw_len};
    strcpy(j->from,m->source);
    strcpy(j->to,m->dest);
    memcpy(j->addresses,f,j->addr_len);
    memcpy(j->info,m->info,j->info_len);
}

bool kiss_job(const uint8_t *f,unsigned n,const char *own,job_t *j)
{
    if (n<17 || n>AX_MAX) return false;
    uint8_t frame[AX_MAX+2];
    memcpy(frame,f,n);
    uint16_t crc=~ax25_crc(f,n);
    frame[n]=crc;
    frame[n+1]=crc>>8;
    rf_meta_t m;
    if (inspect_packet(frame,n+2,own,NULL,&m)!=ELIGIBLE || m.third || m.repeated ||
        m.raw_len!=m.info_len || strcmp(m.source,own)) return false;
    copy_frame(frame,&m,j,KISS_DATA);
    return true;
}

// Only the first unused address of a direct UI frame may be consumed.
bool digi_job(const uint8_t *f,const rf_meta_t *m,const char *own,unsigned mode,job_t *j)
{
    if (!mode || m->repeated || m->third || m->internet || !station_id(m->source) ||
        !strcmp(m->source,own) || !*m->path || m->info<f+23) return false;
    size_t n=strcspn(m->path,",");
    bool wide=(mode&1) && n==7 && !memcmp(m->path,"WIDE1-1",7);
    bool named=(mode&2) && n==strlen(own) && !memcmp(m->path,own,n);
    if (!wide && !named) return false;
    for (const char *p=m->path+n;*p;p+=strcspn(p,",")) {
        p++;
        if (strcspn(p,",")==strlen(own) && !strncmp(p,own,strlen(own))) return false;
    }
    copy_frame(f,m,j,DIGI);
    pack_address(j->addresses+14,own,f[20]&1);
    j->addresses[20]|=0x80;
    return true;
}
