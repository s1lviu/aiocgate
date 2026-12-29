#include "station.h"
#include "kiss.h"
#include "freertos/semphr.h"
#include "esp_random.h"
#include <stdio.h>
#include <string.h>

static route_t db;
static SemaphoreHandle_t lock;
static QueueHandle_t jobs;
static atomic_uint idle_after,supervise_until,web_owner;
static double base_lat,base_lon;
static bool have_base;

void gateway_init(void)
{
    station_init();
    lock=xSemaphoreCreateMutex();
    jobs=xQueueCreate(4,sizeof(job_t));
    configASSERT(lock && jobs);
    signal_busy(2000);
}

void signal_busy(unsigned ms)
{
    idle_after=now_ms()+ms+esp_random()%201;
    stats.idle=0;
}

bool idle_channel(void)
{
    return (int32_t)(now_ms()-idle_after)>=0;
}

bool tx_window_valid(void)
{
    if (stats.testing) return false;
    if (stats.autonomous) return stats.tx_active==TWO_WAY && stats.rx && stats.hid &&
        tuning.noise && stats.learned && !stats.updating;
    return stats.tx_active==BENCH || (stats.tx_active && (int32_t)(supervise_until-now_ms())>0);
}

static bool renew(unsigned ticket)
{
    if (stats.autonomous || ticket!=web_owner || stats.tx_active==BENCH || !tx_window_valid()) return false;
    supervise_until=now_ms()+6000;
    return true;
}

bool renew_supervision(void) { return renew(0); }

bool web_ping(unsigned ticket)
{
    return ticket && ready_to_gate() && renew(ticket);
}

bool ready_to_gate(void)
{
    return stats.tx_active==TWO_WAY && stats.wifi && stats.is==IS_UP && stats.hid &&
           stats.rx && !stats.updating && tx_window_valid();
}

void cancel_tx(void)
{
    stats.tx_active=RX_ONLY;
    stats.autonomous=false;
    stats.tx_epoch++;
    cancel_mail(true);
    supervise_until=0;
    web_owner=0;
    stats.bench=0;
    xQueueReset(jobs);
}

void network_pause(void)
{
    cancel_mail(false);
    if (stats.tx_active!=TWO_WAY) return;
    if (!stats.autonomous || stats.ptt) { cancel_tx(); return; }
    // Keep the operator's choice, never replay a message from a previous connection.
    stats.tx_epoch++;
    xQueueReset(jobs);
    xSemaphoreTake(lock,portMAX_DELAY);
    memset(db.pending,0,sizeof db.pending);
    xSemaphoreGive(lock);
    signal_busy(1500);
}

static bool can_start(mode_t_radio mode)
{
    return !stats.tx_active && !stats.ptt && !stats.testing && !stats.updating && !stats.recalibrate &&
        stats.rx && stats.hid && station_id(config.call) &&
        (mode!=TWO_WAY || (tuning.noise && stats.wifi && stats.is==IS_UP));
}

bool can_auto_start(void)
{
    return stats.learned && !stats.loud && !stats.tx_save_error && can_start(TWO_WAY);
}

static bool start_mode(mode_t_radio mode,unsigned ticket,bool autonomous)
{
    if (autonomous ? !can_auto_start() : (auto_configured() || !can_start(mode))) return false;
    cancel_tx();
    if (mode==TWO_WAY) {
        xSemaphoreTake(lock,portMAX_DELAY);
        memset(db.pending,0,sizeof db.pending);
        xSemaphoreGive(lock);
    }
    signal_busy(1500);
    web_owner=ticket;
    stats.autonomous=autonomous;
    supervise_until=autonomous ? 0 : now_ms()+6000;
    stats.bench=mode==BENCH?100:mode==LOAD_TEST?1:0;
    stats.tx_active=mode;
    return true;
}

bool change_mode(mode_t_radio mode)
{
    if (mode==RX_ONLY) { cancel_tx(); return true; }
    return start_mode(mode,0,false);
}

bool web_start(unsigned ticket)
{
    return ticket && start_mode(TWO_WAY,ticket,false);
}

bool auto_start(void)
{
    return stats.tx_saved && start_mode(TWO_WAY,0,true);
}

static void log_reason(decision_t d)
{
    stats.last_reason=d;
    if (d==ACCEPT) stats.approved++;
    else stats.rejected++;
}

// A local request can originate one fixed status packet. No coordinates or IS copy.
bool queue_rf_test(void)
{
    bool queued=false;
    xSemaphoreTake(lock,portMAX_DELAY);
    int64_t now=tick_ms();
    if (stats.autonomous && ready_to_gate() && !stats.ptt && !stats.loud && stats.idle &&
        idle_channel() && now/1000>=stats.rf_next) {
        unsigned id=esp_random() | 1u;
        job_t j={.at=now,.kind=RF_TEST,.epoch=stats.tx_epoch};
        j.info_len=snprintf(j.info,sizeof j.info,">AIOCgate RF test %08X",id);
        if (recheck(&db,&j,now)==ACCEPT && xQueueSend(jobs,&j,0)) {
            stats.rf_next=(unsigned)(now/1000)+301;
            stats.rf_sent=0;
            stats.rf_id=id;
            queued=true;
        }
    }
    xSemaphoreGive(lock);
    return queued;
}

static void log_job(const job_t *j,const char *path,const char *reason)
{
    char line[LINE_SIZE];
    int n;
    if (j->addr_len) {
        char header[112];
        if (!ax_header(j->addresses,j->addr_len,header)) return;
        n=snprintf(line,sizeof line,"%s:",header);
    } else n=snprintf(line,sizeof line,"%s>APZAIG:",config.call);
    if (n<0 || j->info_len>INFO_MAX) return;
    memcpy(line+n,j->info,j->info_len);
    log_bytes(path,reason,line,n+j->info_len);
}

bool queue_local(job_t *j)
{
    xSemaphoreTake(lock,portMAX_DELAY);
    j->at=tick_ms();
    if (j->kind!=PERSONAL) j->epoch=stats.tx_epoch;
    decision_t d=j->epoch==stats.tx_epoch && stats.autonomous && ready_to_gate() && !stats.loud ? recheck(&db,j,j->at) : INHIBIT;
    if (d==ACCEPT && !xQueueSend(jobs,j,0)) d=FULL;
    xSemaphoreGive(lock);
    if (d!=ACCEPT) { log_reason(d); log_job(j,"TX ?",reasons[d]); }
    return d==ACCEPT;
}

static decision_t consider(job_t *j,decision_t d)
{
    if (d==ACCEPT && ready_to_gate()) {
        j->epoch=stats.tx_epoch;
        if (!xQueueSend(jobs,j,0)) d=FULL;
    }
    log_reason(d);
    return d;
}

static bool observe_frame(const rf_meta_t *m,bool accepted)
{
    if (!strcmp(m->source,config.call)) return false;
    int64_t t=tick_ms();
    xSemaphoreTake(lock,portMAX_DELAY);
    bool direct=observe_rf(&db,m,accepted,t);
    if (m->query) {
        job_t j;
        decision_t d=query_job(&db,m,t,&j);
        consider(&j,d);
    }
    xSemaphoreGive(lock);
    return direct && ready_to_gate();
}

void receive_frame(const uint8_t *f, unsigned len)
{
    packet_t packet={.when=now_ms(),.session=stats.sessions};
    bool online=stats.is==IS_UP && stats.wifi;
    rf_meta_t meta;
    result_t result=inspect_packet(f,len,config.call[0] ? config.call : "N0CALL",&packet,&meta);
    if (result==NOT_UI) return;
    if (result==BAD_FCS) { stats.bad++; signal_busy(500); return; }
    stats.good++;
    signal_busy(500);
    if (options.kiss) kiss_forward(f,len-2);
    char raw[LINE_SIZE];
    int prefix=snprintf(raw,sizeof raw,"%s>%s%s%s:",meta.source,meta.dest,*meta.path?",":"",meta.path);
    if (prefix<0 || prefix+meta.raw_len>=sizeof raw) return;
    memcpy(raw+prefix,meta.info,meta.raw_len);
    const char *why= !strcmp(meta.source,config.call) ? "own" :
        result==BLOCKED ? rf_reasons[meta.reason] : "valid";
    log_bytes("RX",why,raw,prefix+meta.raw_len);
    bool direct=observe_frame(&meta,result==ELIGIBLE);
    if (!strcmp(meta.source,config.call)) { stats.blocked++; stats.rf_reason=RF_SELF; return; }
    if (result==BLOCKED) { stats.blocked++; stats.rf_reason=meta.reason; return; }
    if (direct) packet.line[meta.q_index]='R';
    if (!config.call[0] || stats.testing) return;
    // The local mailbox is text only. Never ACK a prefix cut short by an embedded NUL.
    if (!meta.third && !meta.multiline && *meta.info==':' && !memchr(meta.info,0,meta.info_len)) {
        raw[prefix+meta.info_len]=0;
        receive_message(meta.source,raw+prefix,true);
    }
    if (options.digi) {
        job_t j;
        if (digi_job(f,&meta,config.call,options.digi,&j)) queue_local(&j);
    }
    online=online && stats.wifi && stats.is==IS_UP && stats.sessions==packet.session;
    if (!online || !xQueueSend(packets,&packet,0)) {
        stats.dropped++;
        log_bytes("RF>IS",online?"queue-full":"offline",packet.line,packet.len);
    }
}

void incoming(const char *line,size_t size,void *ctx)
{
    (void)ctx;
    job_t j;
    xSemaphoreTake(lock,portMAX_DELAY);
    decision_t d=prepare_job(&db,line,size,config.call,tick_ms(),&j);
    bool own=d==ACCEPT && j.kind==PERSONAL;
    if (!own) d=consider(&j,d);
    xSemaphoreGive(lock);
    if (own && !receive_message(j.from,j.info,false)) d=MALFORMED;
    log_bytes("IS RX",d!=ACCEPT?reasons[d]:own?"inbox":ready_to_gate()?"eligible":"tx-off",line,size);
}

unsigned heard_snapshot(station_t *out,unsigned index,decision_t *area)
{
    if (index>=HEARD_MAX) return 0;
    xSemaphoreTake(lock,portMAX_DELAY);
    *out=db.stations[index];
    *area=locality(&db,out,tick_ms());
    xSemaphoreGive(lock);
    return out->count;
}

int station_distance(const station_t *s)
{
    if (!s->fix || !have_base || tick_ms()-s->fix>=LOCAL_MS) return -1;
    return distance_m(base_lat,base_lon,s->lat,s->lon);
}

void init_location(void)
{
    const char *p=strchr(position,':');
    have_base=p && parse_fix(p+1,strlen(p+1),&base_lat,&base_lon);
}

void print_heard(void)
{
    station_t s;
    for (unsigned i=0;i<HEARD_MAX;i++) {
        decision_t area;
        if (!heard_snapshot(&s,i,&area)) continue;
        int64_t now=tick_ms();
        printf("HEARD call=%s count=%u local=%u rf_age=%lld direct_age=%lld path=%s meters=%d fix_age=%lld repeated_age=%lld online_age=%lld locality=%s\n",
               s.call,s.count,(unsigned)(area==ACCEPT),s.heard?(now-s.heard)/1000:-1LL,
               s.direct?(now-s.direct)/1000:-1LL,*s.path?s.path:"-",station_distance(&s),
               s.fix?(now-s.fix)/1000:-1LL,s.repeated?(now-s.repeated)/1000:-1LL,
               s.internet?(now-s.internet)/1000:-1LL,reasons[area]);
    }
    puts("IG END");
    fflush(stdout);
}

bool next_job(job_t *j)
{
    if (stats.updating || !stats.hid || !stats.rx || !stats.tx_active) return false;
    if (!tx_window_valid()) {
        cancel_tx();
        return false;
    }
    if (stats.tx_active==BENCH || stats.tx_active==LOAD_TEST) {
        if (!stats.bench || !idle_channel()) return false;
        *j=(job_t){.at=tick_ms(),.kind=CAPABILITY,.epoch=stats.tx_epoch};
        j->info_len=snprintf(j->info,sizeof j->info,">AIOCgate local test %u",stats.bench);
        return true;
    }
    if (!ready_to_gate()) return false;
    if (!xQueuePeek(jobs,j,0)) return false;
    if (!idle_channel() && tick_ms()-j->at<QUEUE_MS) return false;
    if (!xQueueReceive(jobs,j,0)) return false;
    if (!idle_channel()) { log_reason(CHANNEL_BUSY); log_job(j,"TX ?","channel"); return false; }
    return true;
}

bool commit_job(job_t *j,bool reserve)
{
    if (!tx_window_valid() || j->epoch!=stats.tx_epoch || stats.updating || !stats.hid || !stats.rx) return false;
    if (j->kind>=RF_TEST && (!stats.autonomous || stats.loud)) return false;
    if (j->ticket && !pending_message(j->ticket,false)) return false;
    if (stats.tx_active==BENCH || stats.tx_active==LOAD_TEST) return stats.bench>0 && idle_channel();
    if (!ready_to_gate() || !idle_channel()) return false;
    int64_t now=tick_ms();
    xSemaphoreTake(lock,portMAX_DELAY);
    decision_t d=recheck(&db,j,now);
    if (reserve && d==ACCEPT) tx_started(&db,j,now);
    xSemaphoreGive(lock);
    if (d!=ACCEPT) { log_reason(d); log_job(j,"TX ?",reasons[d]); }
    return d==ACCEPT;
}

void complete_job(const job_t *j,bool delivered)
{
    signal_busy(500);
    if (!delivered) {
        log_job(j,"TX ?","failed");
        stats.tx_err++;
        cancel_tx();
        return;
    }
    if (j->epoch!=stats.tx_epoch) return;
    if (stats.tx_active==TWO_WAY) {
        xSemaphoreTake(lock,portMAX_DELAY);
        tx_delivered(&db,j,tick_ms());
        if (j->kind==RF_TEST) stats.rf_sent=stats.rf_id;
        xSemaphoreGive(lock);
        if (j->kind==KISS_DATA) stats.kiss_tx++;
        if (j->kind==DIGI) stats.digi_tx++;
        if (j->kind==RF_POSITION) stats.rf_positions++;
        stats.tx++;
        log_job(j,"TX","sent");
    } else if (stats.bench) {
        stats.bench_ok++;
        unsigned left=stats.bench;
        if (left && atomic_compare_exchange_strong(&stats.bench,&left,left-1) && left==1) cancel_tx();
    }
}
