// Run the actual gateway and half-duplex control against a deterministic USB fixture.
#include "board.h"
#include "../vendor/usb_host_uac2/uac2_tx_sizing.h"

typedef int esp_err_t,uac2_host_device_handle_t,uac2_host_device_event_t;
enum {ESP_FAIL=-1,ESP_OK,ESP_ERR_INVALID_RESPONSE,UAC2_HOST_DEVICE_EVENT_RX_DONE,
    UAC2_HOST_DEVICE_EVENT_TX_DONE,UAC2_HOST_DEVICE_EVENT_DISCONNECTED,UAC2_HOST_DEVICE_EVENT_STREAM_ERROR};
typedef struct { int addr,iface_num,buffer_size; void (*callback)(int,int,void*); } uac2_host_device_config_t;
typedef struct { int channels,bit_resolution,sample_freq; } uac2_host_stream_config_t;
typedef struct { int ep_addr,fb_ep_addr,sub_slot_size; } uac2_host_stream_info_t;
typedef struct { unsigned ring_bytes,gap_bytes,in_flight_us; } uac2_host_buffer_status_t;
#include "radio.h"
enum failure { OK, BUSY, BREAK_WIFI, DROP_USB, STALL, STOP, GAP, KEY_FAIL, UNKEY_RETRY,
               UNKEY_FAIL, BAD_CLOCK, NO_FEEDBACK, NO_RX, NO_HID, LATE_ONLINE, TX_TIMEOUT };
static enum failure fault;
static unsigned playing,keys,releases,writes;
static int uac2_host_device_open(const uac2_host_device_config_t *c,int *h)
{
    assert(c->iface_num==1 && !playing && c->callback==stream_event);
    *h=1;
    return ESP_OK;
}
static int uac2_host_device_close(int h) { assert(h==1 && !playing); return ESP_OK; }
static int uac2_host_device_start(int h,const uac2_host_stream_config_t *fmt)
{
    assert(!playing && fmt->channels==1 && fmt->bit_resolution==16 && fmt->sample_freq==48000);
    if (fault==NO_RX && h==2) return ESP_FAIL;
    playing=h;
    return ESP_OK;
}
static int uac2_host_device_stop(int h)
{
    assert(playing==(unsigned)h);
    playing=0;
    return ESP_OK;
}
static int uac2_host_device_get_stream_info(int h,uac2_host_stream_info_t *info)
{
    assert(h==1);
    *info=(uac2_host_stream_info_t){2,fault==NO_FEEDBACK?0:0x82,2};
    return ESP_OK;
}
static int uac2_host_device_get_sample_rate(int h,uint32_t *hz)
{
    *hz=h==1 && fault==BAD_CLOCK?44100:48000;
    if (h==1 && fault==LATE_ONLINE) incoming("YO0MOB-7>APRS,TCPIP*,qAC,TEST:>online",NULL);
    return ESP_OK;
}
static int uac2_aioc_check(int h) { assert(h==1); return fault==NO_HID?ESP_FAIL:ESP_OK; }
static int uac2_aioc_ptt(int h,bool active)
{
    assert(h==1 && stats.ptt);
    if (active) {
        assert(playing==1 && ++keys==1);
        return fault==KEY_FAIL?ESP_FAIL:ESP_OK;
    }
    releases++;
    return fault==UNKEY_FAIL || (fault==UNKEY_RETRY && releases==1)?ESP_FAIL:ESP_OK;
}
static int uac2_host_device_write(int h,const uint8_t *pcm,size_t n,unsigned timeout)
{
    assert(h==1 && keys && !releases && pcm && n<=960 && timeout==50);
    writes++;
    if (fault==BREAK_WIFI) stats.wifi=0;
    if (fault==DROP_USB) stream_event(h,UAC2_HOST_DEVICE_EVENT_DISCONNECTED,NULL);
    if (fault==STOP) cancel_tx();
    if (fault==STALL) return ESP_FAIL;
    vTaskDelay(fault==TX_TIMEOUT?100:10);
    return ESP_OK;
}
static int uac2_host_device_get_buffer_status(int h,uac2_host_buffer_status_t *b)
{
    assert(h==1);
    *b=(uac2_host_buffer_status_t){0,fault==GAP?2:0,9000};
    return ESP_OK;
}
#include "radio.c"

typedef struct { size_t content_len; const char *body; char response[20]; } httpd_req_t;
enum {HTTPD_400_BAD_REQUEST=400};
static bool receive_body(httpd_req_t *req,char *dst,size_t n)
{
    memcpy(dst,req->body,n);
    return true;
}
static int httpd_resp_send_err(httpd_req_t *req,int code,const char *msg)
{
    assert(req && *msg);
    return code;
}
static int httpd_resp_sendstr(httpd_req_t *req,const char *msg)
{
    assert(strlen(msg)<sizeof req->response);
    strcpy(req->response,msg);
    return ESP_OK;
}
static int json_status(httpd_req_t *req) { assert(req); return 200; }
enum { ESP_ERR_NVS_NOT_FOUND=5, nvs=1 };
static uint8_t flash[16];
static bool stored,fail_commit,fail_erase,restarted;
static unsigned commits;
static void esp_restart(void) { restarted=true; }
static bool admin_running(void) { return true; }
static int nvs_get_blob(int h,const char *key,void *dst,size_t *size)
{
    assert(h==nvs && !strcmp(key,"auto1"));
    if (!stored) return ESP_ERR_NVS_NOT_FOUND;
    if (dst) { assert(*size>=sizeof flash); memcpy(dst,flash,sizeof flash); }
    *size=sizeof flash;
    return ESP_OK;
}
static int nvs_set_blob(int h,const char *key,const void *src,size_t size)
{
    assert(h==nvs && !strcmp(key,"auto1") && size==sizeof flash);
    memcpy(flash,src,size);
    stored=true;
    return ESP_OK;
}
static int nvs_erase_key(int h,const char *key)
{
    assert(h==nvs && !strcmp(key,"auto1"));
    if (fail_erase) return ESP_FAIL;
    if (!stored) return ESP_ERR_NVS_NOT_FOUND;
    stored=false;
    return ESP_OK;
}
static int nvs_commit(int h) { assert(h==nvs); commits++; return fail_commit?ESP_FAIL:ESP_OK; }
#include "auto_tx.h"
#include "web_tx.h"

static void check_restart(void)
{
    job_t j;
    httpd_req_t restart={.body="RESTART",.content_len=7};
    assert(stats.tx_saved && stored && stats.autonomous && !stats.tx_pending);
    stats.ptt=1;
    assert(restart_node(&restart)==400 && !restarted);
    stats.ptt=0;
    radio_in_use=true;
    assert(restart_node(&restart)==400 && !restarted);
    radio_in_use=false;
    assert(restart_node(&restart)==ESP_OK && restarted && !stats.tx_active);
    stats=(stats_t){0};
    tuning=(tuning_t){0};
    gateway_init();
    load_autonomous();
    assert(stats.tx_saved && stats.tx_pending && !stats.autonomous && !tuning.noise);
    assert(tuning.amplitude==2100 && tuning.lead_ms==280 && tuning.tail_ms==40);
    unsigned before=commits;
    vTaskDelay(120000);
    stats.idle=1;
    resume_if_ready();
    assert(!stats.tx_active && !keys);
    stats.rx=stats.hid=stats.wifi=1;
    stats.is=IS_UP;
    resume_if_ready();
    assert(!stats.tx_active && !keys && !web_start(42));
    tuning.noise=96;
    stats.learned=1;
    stats.wifi=0;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.wifi=1;
    stats.is=IS_REJECTED;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.is=IS_UP;
    stats.hid=0;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.hid=1;
    stats.updating=true;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.updating=false;
    stats.loud=1;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.loud=0;
    signal_busy(500);
    resume_if_ready();
    assert(!stats.tx_active && stats.tx_pending && !keys);
    vTaskDelay(1000);
    stats.idle=1;
    resume_if_ready();
    assert(ready_to_gate() && stats.autonomous && !stats.tx_pending && !stats.ptt && !next_job(&j));
    assert(commits==before && !keys);
    cancel_tx();
    vTaskDelay(5000);
    stats.idle=1;
    resume_if_ready();
    assert(!stats.tx_active && !keys);
    load_autonomous();
    assert(stats.tx_pending && set_autonomous(false) && !stored);
    resume_if_ready();
    assert(!stats.tx_pending && !stats.tx_saved && !stats.tx_active && !keys);
    load_autonomous();
    assert(!auto_configured() && !stats.tx_pending);
    fail_commit=true;
    assert(!set_autonomous(true) && !stats.tx_active && !stored && stats.tx_save_error);
    fail_commit=false;
    assert(set_autonomous(false) && !auto_configured());
    assert(set_autonomous(true) && stored);
    fail_erase=true;
    assert(!set_autonomous(false) && stats.tx_save_error && !stats.tx_pending && !stats.tx_active);
    fail_erase=false;
    stats=(stats_t){0};
    flash[0]^=1;
    load_autonomous();
    assert(stats.tx_save_error && !stats.tx_pending && !stats.tx_saved);
    flash[0]^=1;
    memset(flash+10,0,2);
    stats=(stats_t){0};
    load_autonomous();
    assert(stats.tx_save_error && !stats.tx_pending && !stats.tx_saved);
    assert(set_autonomous(false) && !stored);
    tuning=(tuning_t){.amplitude=2000,.lead_ms=300,.tail_ms=50};
    puts("PASS: stored TX, reboot with fresh RX, delayed network, stop during startup, flash errors and wrong profile");
}

static void check_web(void)
{
    tx_settings=xSemaphoreCreateMutex();
    httpd_req_t begin={.body="LIVE SUPERVISED DIRECT"};
    begin.content_len=strlen(begin.body);
    httpd_req_t ping={.body=begin.response,.content_len=13};
    httpd_req_t other={.body="PING deadbeef",.content_len=13};
    httpd_req_t bench={.body="BENCH AIOC-UNPLUGGED-FROM-RADIO"};
    bench.content_len=strlen(bench.body);
    cancel_tx();
    assert(web_tx(&other)==400 && web_tx(&bench)==400);
    tuning.noise=0;
    assert(web_tx(&begin)==400);
    tuning.noise=1200;
    stats.is=IS_WAIT;
    assert(web_tx(&begin)==400);
    stats.is=IS_UP;
    stats.hid=0;
    assert(web_tx(&begin)==400);
    stats.hid=1;
    assert(web_tx(&begin)==ESP_OK && ready_to_gate() && strlen(ping.body)==13);
    assert(web_tx(&begin)==400 && !renew_supervision() && !stats.ptt);
    vTaskDelay(5000);
    assert(web_tx(&ping)==200 && web_tx(&other)==400);
    vTaskDelay(5000);
    assert(ready_to_gate() && web_tx(&other)==400);
    vTaskDelay(1001);
    job_t job;
    assert(web_tx(&ping)==400 && !next_job(&job) && !stats.tx_active && !keys);
    assert(change_mode(TWO_WAY) && web_tx(&ping)==400 && renew_supervision());
    cancel_tx();
    assert(web_tx(&ping)==400 && !stats.tx_active);
    httpd_req_t automatic={.body="AUTO RESUME",.content_len=11};
    stats.learned=0;
    assert(web_tx(&automatic)==400);
    stats.learned=1;
    stats.loud=1;
    assert(web_tx(&automatic)==400);
    stats.loud=0;
    tuning.amplitude=2100;
    tuning.lead_ms=280;
    tuning.tail_ms=40;
    assert(!stored && web_tx(&automatic)==ESP_OK && stats.tx_pending && !stats.tx_active);
    resume_if_ready();
    assert(!stats.tx_active && stats.tx_pending && !keys);
    vTaskDelay(2000);
    stats.idle=1;
    resume_if_ready();
    assert(stats.autonomous && ready_to_gate() && commits==1);
    vTaskDelay(86400000);
    assert(ready_to_gate() && !renew_supervision() && !web_ping(1) && web_tx(&ping)==400);
    assert(!next_job(&job) && !stats.ptt && !keys);
    rf_meta_t m={.source="YO0MOB-7"};
    assert(observe_frame(&m,true));
    incoming("YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 :Test{71",NULL);
    assert(used==1);
    stats.is=IS_WAIT;
    network_pause();
    assert(!used && !ready_to_gate() && stats.autonomous && !next_job(&job));
    stats.is=IS_UP;
    vTaskDelay(2000);
    assert(ready_to_gate() && !next_job(&job));
    stream_event(0,UAC2_HOST_DEVICE_EVENT_STREAM_ERROR,NULL);
    assert(lost && stats.tx_pending && stats.recovering && !stats.tx_active && !stats.hid && !keys);
    stats.hid=1;
    stats.idle=1;
    resume_if_ready();
    assert(!stats.tx_active && stats.tx_pending);
    lost=false;
    stats.learned=0;
    resume_if_ready();
    assert(!stats.tx_active);
    stats.learned=1;
    resume_if_ready();
    assert(stats.recoveries==1 && !stats.recovering && ready_to_gate() && !keys);
    vTaskDelay(2000);
    puts("PASS: transient USB recovery gated by fresh audio, HID, idle channel and saved operator intent");
    check_restart();
    assert(!ready_to_gate() && !stats.autonomous && !stats.tx_active);
    puts("PASS: autonomous TX, one simulated day without browser, no spontaneous PTT, no replay after reconnect");
    puts("PASS: web TX prerequisites, operator heartbeat, stale/foreign sessions, COM isolation, fail-closed timeout");
}

static void setup_mode(enum failure f,bool autonomous)
{
    fault=f;
    playing=2;
    keys=releases=writes=0;
    lost=false;
    clock_us=(INT64_C(4294967296)-3500)*1000;
    memset(&db,0,sizeof db);
    stats=(stats_t){.rx=1,.hid=1,.wifi=1,.is=IS_UP};
    tuning.noise=1200;
    gateway_init();
    stats.learned=1;
    stats.tx_saved=autonomous;
    assert(autonomous ? auto_start() : change_mode(TWO_WAY));
    rf_meta_t m={.source="YO0MOB-7"};
    assert(observe_frame(&m,true));
    incoming("YO0ABC>APRS,TCPIP*,qAC,TEST::YO0MOB-7 :Hello{01",NULL);
    vTaskDelay(1800);
    assert(stats.approved==1 && used==1);
}

static void setup(enum failure f) { setup_mode(f,false); }

static void check_rf_test(void)
{
    httpd_req_t request={.body="RF TEST",.content_len=7};
    httpd_req_t extra={.body="RF TEST data",.content_len=12};
    job_t j;
    setup(OK);
    xQueueReset(jobs);
    stats.idle=1;
    assert(web_tx(&request)==400 && !used);
    setup_mode(OK,true);
    xQueueReset(jobs);
    signal_busy(500);
    assert(web_tx(&request)==400 && !used);
    vTaskDelay(1000);
    stats.idle=1;
    stats.loud=1;
    assert(web_tx(&request)==400 && !used);
    stats.loud=0;
    assert(web_tx(&extra)==400 && !used);
    assert(web_tx(&request)==ESP_OK && used==1 && !queued && !keys && !stats.rf_sent);
    assert(web_tx(&request)==400 && used==1);
    assert(next_job(&j) && j.kind==RF_TEST && !strcmp(j.info,">AIOCgate RF test 00000001"));
    assert(radio_transmit(2,1,&j) && stats.rf_sent==1 && stats.rf_id==1);
    assert(!stats.ptt && keys==1 && releases==1 && stats.tx==1 && !stats.tx_err && playing==2);
    vTaskDelay(7000);
    stats.idle=1;
    assert(!next_job(&j) && web_tx(&request)==400 && !queued && !used);
    vTaskDelay(300000);
    assert(web_tx(&request)==ESP_OK);
    cancel_tx();
    assert(!next_job(&j) && !stats.rf_sent && !used && keys==1);
    puts("PASS: one RF status, no IS copy, no custom payload, busy/overload/stop, cooldown, PTT released");
}

int main(void)
{
    uint32_t rate=0,nominal=uac2_tx_nominal_q16(48000),sum=0,acc=0;
    uint8_t short_fb[]={0,0x10,0x0c}, long_fb[]={0,0x40,0x30,0};
    assert(uac2_feedback_decode_q16(short_fb,3,&rate) && rate==nominal+16384);
    assert(uac2_feedback_decode_q16(long_fb,4,&rate) && rate==nominal+16384);
    assert(!uac2_feedback_decode_q16(long_fb,2,&rate) && rate==nominal+16384);
    assert(uac2_tx_rate_q16(nominal,0)==nominal);
    assert(uac2_tx_rate_q16(nominal,nominal+65537)==nominal);
    for (unsigned i=0;i<1000;i++)
        sum+=uac2_tx_next_packet_samples(uac2_tx_rate_q16(nominal,rate),&acc,49);
    assert(sum==48250 && !acc);
    job_t j;
    setup(OK);
    check_web();
    check_rf_test();
    setup(OK);
    have_base=true;
    base_lat=45; base_lon=25;
    station_t fix={.lat=46,.lon=25,.fix=tick_ms()};
    assert(station_distance(&fix)==111195);
    vTaskDelay(LOCAL_MS);
    assert(station_distance(&fix)==-1);
    setup(OK);
    cancel_tx();
    assert(!used && !next_job(&j) && !renew_supervision());
    stats.updating=1;
    assert(!change_mode(TWO_WAY) && !change_mode(LOAD_TEST));
    setup(OK);
    vTaskDelay(4000);
    assert(renew_supervision());
    vTaskDelay(6001);
    assert(!renew_supervision() && !next_job(&j) && !keys && !stats.tx_active);
    setup(BUSY);
    signal_busy(350);
    assert(!next_job(&j));
    for (unsigned i=0;i<31;i++) {
        vTaskDelay(1000);
        signal_busy(350);
        assert(renew_supervision() && !next_job(&j));
    }
    assert(!used && !keys && stats.last_reason==CHANNEL_BUSY);
    for (int mode=0;mode<2;mode++) for (int i=0;i<=TX_TIMEOUT;i++) {
        setup_mode((enum failure)i,mode!=0);
        assert(next_job(&j) && radio_transmit(2,1,&j));
        if (fault==OK || fault==BUSY) {
            assert(stats.tx==1 && !stats.tx_err && keys==1 && releases==1 && writes>10);
        } else {
            assert(stats.tx_err==1 && !stats.tx_active && !stats.tx && !used);
            if (fault==BAD_CLOCK || fault==NO_FEEDBACK || fault==NO_HID || fault==LATE_ONLINE)
                assert(!keys && !releases);
            else assert(keys==1 && releases==(fault==UNKEY_FAIL?3u:fault==UNKEY_RETRY?2u:1u));
            if (fault==DROP_USB || fault==NO_RX) assert(lost);
            if (fault==UNKEY_FAIL) assert(!stats.hid && !change_mode(TWO_WAY));
        }
        assert(stats.ptt==(fault==UNKEY_FAIL) && !radio_in_use);
    }
    puts("PASS: USB 10.14 and 16.16 feedback, simulated radio, lease, busy expiry, Wi-Fi, unplug, timeout, PTT errors, RX restart, eligibility");
}
