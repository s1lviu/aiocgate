#include "station.h"
#include "freertos/semphr.h"
#include "esp_random.h"
#include <stdio.h>
#include <string.h>

static SemaphoreHandle_t activity;
static log_entry_t journal[LOG_SIZE];
static unsigned cursor,sequence;
static bucket_t history[BUCKETS];
static mail_t mailbox[INBOX_SIZE];
static int64_t next_beacon;

void station_init(void)
{
    activity=xSemaphoreCreateMutex();
    configASSERT(activity);
    sequence=esp_random()&0xffff;
    next_beacon=0;
}

void log_packet(const char *path,const char *reason,const char *line)
{
    log_bytes(path,reason,line,strlen(line));
}

void log_bytes(const char *path,const char *reason,const char *line,size_t n)
{
    xSemaphoreTake(activity,portMAX_DELAY);
    log_entry_t *e=&journal[cursor++%LOG_SIZE];
    e->at=tick_ms();
    e->path=path;
    e->reason=reason;
    if (n>=2 && !memcmp(line+n-2,"\r\n",2)) n-=2;
    if (n>=sizeof e->line) n=sizeof e->line-1;
    e->len=n;
    memcpy(e->line,line,n);
    e->line[n]=0;
    unsigned slot=e->at/BUCKET_MS;
    bucket_t *b=history+slot%BUCKETS;
    if (slot!=b->slot) *b=(bucket_t){.slot=slot};
    if (!strcmp(path,"RX")) b->rx++;
    else if (!strcmp(path,"TX")) b->tx++;
    else if (!strcmp(path,"RF>IS") && !strcmp(reason,"sent")) b->sent++;
    xSemaphoreGive(activity);
}

bool read_log(unsigned offset,log_entry_t *out)
{
    if (offset>=LOG_SIZE) return false;
    xSemaphoreTake(activity,portMAX_DELAY);
    *out=journal[(cursor-1-offset)%LOG_SIZE];
    xSemaphoreGive(activity);
    return out->at!=0;
}

void read_buckets(bucket_t *out,unsigned slot,unsigned n)
{
    xSemaphoreTake(activity,portMAX_DELAY);
    for (unsigned i=0;i<n;i++,slot++) {
        bucket_t *b=&history[slot%BUCKETS];
        out[i]=b->slot==slot?*b:(bucket_t){.slot=slot};
    }
    xSemaphoreGive(activity);
}

bool read_message(unsigned index,mail_t *out)
{
    if (index>=INBOX_SIZE) return false;
    xSemaphoreTake(activity,portMAX_DELAY);
    *out=mailbox[index];
    xSemaphoreGive(activity);
    return out->at!=0;
}

static bool valid_body(const char *text)
{
    if (!*text || strlen(text)>67 || strspn(text," ")==strlen(text)) return false;
    for (;*text;text++)
        if (*text<32 || *text>126 || strchr("|~{",*text)) return false;
    return true;
}

static bool valid_id(const char *s)
{
    return *s && strlen(s)<=5 && !s[strspn(s,"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")];
}

// Reserve room for incoming messages even with several outstanding retries.
static mail_t *insert_mail(const char *peer,const char *text,bool rf,delivery_t state)
{
    mail_t *old=NULL;
    unsigned active=0;
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *m=mailbox+i;
        if (m->state==WAITING) active++;
        else if (!old || m->at<old->at) old=m;
    }
    if (!old || (state==WAITING && active>=4)) return NULL;
    int64_t now=tick_ms();
    *old=(mail_t){.at=now,.next=now,.ticket=++sequence,.rf=rf,.state=state,.epoch=stats.tx_epoch};
    strcpy(old->peer,peer);
    strcpy(old->text,text);
    return old;
}

bool compose(const char *peer,const char *text,bool rf)
{
    if (stats.testing || stats.updating || !stats.wifi || stats.is!=IS_UP ||
        (rf && (!stats.autonomous || !ready_to_gate() || stats.loud)) ||
        !station_id(peer) || !strcmp(peer,config.call) || !strncmp(peer,"BLN",3) ||
        !strncmp(peer,"NWS",3) || !valid_body(text)) return false;
    xSemaphoreTake(activity,portMAX_DELAY);
    mail_t *m=insert_mail(peer,text,rf,WAITING);
    if (m) snprintf(m->id,sizeof m->id,"%04X",m->ticket&0xffff);
    xSemaphoreGive(activity);
    return m!=NULL;
}

bool pending_message(unsigned ticket,bool cancel)
{
    bool pending=false;
    xSemaphoreTake(activity,portMAX_DELAY);
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *m=mailbox+i;
        if (ticket && ticket==m->ticket && m->state==WAITING) {
            if (cancel) m->state=CANCELLED;
            pending=true;
        }
    }
    xSemaphoreGive(activity);
    return pending;
}

void cancel_mail(bool rf_only)
{
    xSemaphoreTake(activity,portMAX_DELAY);
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *m=mailbox+i;
        if (rf_only && !m->rf) continue;
        if (m->state==WAITING) m->state=CANCELLED;
        if (m->state==RECEIVED && m->attempts==1) m->attempts=2;
    }
    xSemaphoreGive(activity);
}

static bool match_ack(const char *from,const char *id,bool rejected)
{
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *m=mailbox+i;
        if (m->state==WAITING && m->attempts && !strcmp(from,m->peer) && !strcmp(m->id,id)) {
            m->state=rejected?REFUSED:ACKED;
            return true;
        }
    }
    return false;
}

bool receive_message(const char *from,const char *info,bool rf)
{
    char prefix[13],text[76];
    snprintf(prefix,sizeof prefix,":%-9s:",config.call);
    if (!station_id(from) || !strcmp(from,config.call) || !station_id(config.call) ||
        strncmp(info,prefix,11) || strlen(info+11)>=sizeof text) return false;
    strcpy(text,info+11);
    if ((!strncmp(text,"ack",3) || !strncmp(text,"rej",3)) && strlen(text)==6 && text[5]=='}')
        text[5]=0;
    if ((!strncmp(text,"ack",3) || !strncmp(text,"rej",3)) && valid_id(text+3)) {
        xSemaphoreTake(activity,portMAX_DELAY);
        match_ack(from,text+3,text[0]=='r');
        xSemaphoreGive(activity);
        return true;
    }
    char *id=strchr(text,'{'),*reply=NULL;
    if (id) {
        *id++=0;
        reply=strchr(id,'}');
        if (reply) {
            *reply++=0;
            if (*reply && !valid_id(reply)) return false;
        }
        if (!valid_id(id)) return false;
    }
    if (!valid_body(text)) return false;
    xSemaphoreTake(activity,portMAX_DELAY);
    if (reply && *reply) match_ack(from,reply,false);
    mail_t *m=NULL;
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *p=mailbox+i;
        if (p->at && p->state==RECEIVED && !strcmp(p->peer,from) && !strcmp(p->text,text) &&
            !strcmp(p->id,id?id:"") && tick_ms()-p->at<(id?1800000:30000)) { m=p; break; }
    }
    if (!m) {
        m=insert_mail(from,text,rf,RECEIVED);
        if (m && id) strcpy(m->id,id);
    }
    // Duplicate messages may mean our last ACK was lost. Keep the same transport.
    if (m && id && !stats.updating && !stats.testing && m->rf==rf &&
        (!rf || (stats.autonomous && ready_to_gate())) &&
        (!m->attempts || tick_ms()-m->next>=10000)) {
        m->next=tick_ms();
        m->epoch=stats.tx_epoch;
        m->attempts=1;
    }
    xSemaphoreGive(activity);
    return m!=NULL;
}

static bool due_mail(mail_t *out,int64_t now)
{
    bool found=false;
    xSemaphoreTake(activity,portMAX_DELAY);
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t *m=mailbox+i;
        if (!m->at) continue;
        if (m->state==RECEIVED && m->attempts==1) {
            m->attempts=2;
            if (now-m->next>10000 || (m->rf && m->epoch!=stats.tx_epoch)) continue;
        } else if (m->state==WAITING) {
            if (m->rf && m->epoch!=stats.tx_epoch) { m->state=CANCELLED; continue; }
            if (now<m->next) continue;
            if (m->attempts>=3 || now-m->at>=240000) { m->state=TIMEOUT; continue; }
            m->next=now+(m->attempts?90000:45000);
            m->attempts++;
        } else continue;
        *out=*m;
        found=true;
        break;
    }
    xSemaphoreGive(activity);
    return found;
}

bool station_tick(int fd)
{
    if (stats.testing || stats.updating || stats.is!=IS_UP) return true;
    int64_t now=tick_ms();
    // Offset RF from our APRS-IS position to avoid suppressing independent reception.
    if (options.rf_minutes && !next_beacon) next_beacon=now+120000;
    if (options.rf_minutes && now>=next_beacon && stats.autonomous && ready_to_gate()) {
        char report[REPORT_LEN];
        next_beacon=now+options.rf_minutes*60000LL;
        if (operational_position(report,position,true)) {
            job_t job={.kind=RF_POSITION};
            char *p=strchr(report,':')+1;
            p[strcspn(p,"\r\n")]=0;
            job.info_len=strlen(p);
            memcpy(job.info,p,job.info_len+1);
            queue_local(&job);
        }
    }
    mail_t m;
    if (!due_mail(&m,now)) return true;
    job_t job={.kind=PERSONAL,.epoch=m.epoch};
    if (m.state==RECEIVED)
        snprintf(job.info,sizeof job.info,":%-9s:ack%s",m.peer,m.id);
    else {
        job.ticket=m.ticket;
        snprintf(job.info,sizeof job.info,":%-9s:%s{%s",m.peer,m.text,m.id);
        if (!pending_message(m.ticket,false)) return true;
    }
    job.info_len=strlen(job.info);
    if (m.rf) {
        if (m.epoch==stats.tx_epoch) queue_local(&job);
        return true;
    }
    char line[LINE_SIZE];
    snprintf(line,sizeof line,"%s>APZAIG,TCPIP*:%s\r\n",config.call,job.info);
    bool ok=send_text(fd,line);
    log_packet("IS TX",ok?"sent":"failed",line);
    return ok;
}
