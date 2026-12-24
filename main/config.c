#include "igate.h"
#include "radio.h"
#include "admin.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "driver/uart.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "freertos/semphr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

config_t config;
char position[REPORT_LEN];
static nvs_handle_t nvs;
_Static_assert(sizeof(config_t)==113,"Wire layout must match configure.py");

// One NVS record binds the operator's choice to this callsign and TX audio.
// The receiver must measure its own floor on every boot.
typedef struct { char call[10]; uint16_t level,lead,tail; } auto_profile_t;
static SemaphoreHandle_t tx_settings;

static void load_autonomous(void)
{
    auto_profile_t p;
    size_t size=sizeof p;
    esp_err_t e=nvs_get_blob(nvs,"auto1",&p,&size);
    if (e==ESP_ERR_NVS_NOT_FOUND) return;
    if (e!=ESP_OK || size!=sizeof p || !station_id(config.call) ||
        strncmp(p.call,config.call,sizeof p.call) || !levels_ok(p.level,p.lead,p.tail)) {
        stats.tx_save_error=true;
        return;
    }
    tuning.amplitude=p.level;
    tuning.lead_ms=p.lead;
    tuning.tail_ms=p.tail;
    stats.tx_saved=stats.tx_pending=true;
}

static bool clear_autonomous(void)
{
    esp_err_t e=nvs_erase_key(nvs,"auto1");
    if ((e!=ESP_OK && e!=ESP_ERR_NVS_NOT_FOUND) || nvs_commit(nvs)!=ESP_OK) return false;
    size_t size=0;
    return nvs_get_blob(nvs,"auto1",NULL,&size)==ESP_ERR_NVS_NOT_FOUND;
}

bool set_autonomous(bool enable)
{
    xSemaphoreTake(tx_settings,portMAX_DELAY);
    bool ok=false;
    if (!enable) {
        stats.tx_pending=stats.recovering=false;
        cancel_tx();
        ok=!auto_configured() || clear_autonomous();
        stats.tx_save_error=!ok;
        if (ok) stats.tx_saved=false;
    } else if (!auto_configured() && !radio_in_use && can_auto_start()) {
        auto_profile_t p={.level=tuning.amplitude,.lead=tuning.lead_ms,.tail=tuning.tail_ms},check;
        memcpy(p.call,config.call,sizeof p.call);
        size_t size=sizeof check;
        ok=levels_ok(p.level,p.lead,p.tail) && nvs_set_blob(nvs,"auto1",&p,sizeof p)==ESP_OK &&
            nvs_commit(nvs)==ESP_OK && nvs_get_blob(nvs,"auto1",&check,&size)==ESP_OK &&
            size==sizeof check && !memcmp(&p,&check,size);
        if (ok) {
            stats.tx_saved=true;
            stats.tx_pending=true;
        } else stats.tx_save_error=!clear_autonomous();
    }
    xSemaphoreGive(tx_settings);
    return ok;
}

void resume_if_ready(void)
{
    // Never block USB reception on a flash write, or retry a failed PTT automatically.
    if (!stats.idle || !admin_running() || !can_auto_start() || !xSemaphoreTake(tx_settings,0)) return;
    if (stats.tx_pending && !radio_in_use && !lost && idle_channel() && auto_start()) {
        stats.tx_pending=false;
        if (atomic_exchange(&stats.recovering,false)) stats.recoveries++;
    }
    xSemaphoreGive(tx_settings);
}

static int nibble(char c)
{
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    return -1;
}

static bool write_profile(const char *key,const profile_t *p)
{
    char tmp[REPORT_LEN];
    return check_profile(p,tmp) && nvs_set_blob(nvs,key,p,sizeof *p)==ESP_OK && nvs_commit(nvs)==ESP_OK;
}

bool save_trial(char *text)
{
    profile_t p;
    return !stats.testing && !stats.updating && !stats.tx_active && !auto_configured() &&
        (!admin_http() || !strncmp(text,"\n\n",2)) && parse_profile(text,&p) && write_profile("pending2",&p);
}

static void check_connection(void *arg)
{
    (void)arg;
    for (unsigned i=0;i<100;i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (stats.wifi && admin_running() && (!config.call[0] || stats.is==IS_UP)) {
            profile_t p={config,options};
            if (!write_profile("profile2",&p)) break;
            stats.testing=false;
            vTaskDelete(NULL);
            return;
        }
    }
    esp_restart();
}

static bool read_profile(const char *key,profile_t *p)
{
    size_t n=sizeof *p;
    char tmp[REPORT_LEN];
    return nvs_get_blob(nvs,key,p,&n)==ESP_OK && n==sizeof *p && check_profile(p,tmp);
}

static bool save_config(const char *hex)
{
    // One CRC-protected message and one NVS update, even if the UART disconnects.
    uint8_t bytes[sizeof(config_t)+4];
    if (strlen(hex)!=2*sizeof bytes) return false;
    for (size_t i=0; i<sizeof bytes; i++) {
        int a=nibble(*hex++), b=nibble(*hex++);
        if (a<0 || b<0) return false;
        bytes[i]=(a<<4)|b;
    }
    config_t c;
    uint32_t expected;
    memcpy(&c,bytes,sizeof c);
    memcpy(&expected,bytes+sizeof c,4);
    if (esp_rom_crc32_le(0,bytes,sizeof c)!=expected) return false;
    // An APRS-only update keeps the existing Wi-Fi credentials entirely on the board.
    if (!c.ssid[0] && !c.password[0] && c.call[0]) {
        memcpy(c.ssid,config.ssid,sizeof c.ssid);
        memcpy(c.password,config.password,sizeof c.password);
    }
    memset(c.reserved,0,sizeof c.reserved);
    if (!config_ok(&c)) return false;
    profile_t p={c,options};
    if (strcmp(c.call,config.call)) {
        p.opts.spec[0]=0;
        p.opts.telemetry=p.opts.digi=p.opts.kiss=p.opts.rf_minutes=0;
    }
    if (strcmp(c.ssid,config.ssid)) {
        esp_err_t e=nvs_erase_key(nvs,"web1");
        if (e!=ESP_OK && e!=ESP_ERR_NVS_NOT_FOUND) return false;
    }
    return write_profile("profile2",&p);
}

static bool save_position(const char *arg)
{
    const char *spec="";
    if (strcmp(arg,"OFF")) {
        if (strlen(arg)<10 || arg[8]!=' ') return false;
        spec=arg+9;
        char crc[9], test[REPORT_LEN];
        snprintf(crc,sizeof crc,"%08x",(unsigned)esp_rom_crc32_le(0,(const uint8_t *)spec,strlen(spec)));
        if (memcmp(arg,crc,8) || !make_position(test,config.call,spec)) return false;
    }
    profile_t p={config,options};
    if (strlen(spec)>=sizeof p.opts.spec) return false;
    strcpy(p.opts.spec,spec);
    if (!*spec) p.opts.rf_minutes=0;
    return write_profile("profile2",&p);
}

static void status(void)
{
    char ip[16];
    lan_address(ip);
    const char *state[]={"off","waiting","login","verified","rejected","unexpected"};
    printf("IGATE v=1 ms=%lld mode=%s rx=%u audio_ms=%llu peak=%u errors=%u "
           "wifi=%u reason=%u is=%s good=%u bad=%u blocked=%u dup=%u dropped=%u sent=%u call=%s "
           "beacon=%u positions=%u reports=%u chip=%d rssi=%d "
           "fw=%s rms=%u clip_ppm=%u dcd=%u clear=%u noise=%u "
           "hid=%u ptt=%u txmode=%u tx=%u tx_err=%u bench=%u bench_ok=%u stage=%u usb_rc=%d underrun=%u "
           "eligible=%u refused=%u decision=%s rf_reason=%s minheap=%u ip=%s web=%u http=%u ota=%u telemetry=%u samples=%u trial=%u level=%u lead=%u tail=%u usb_starts=%u wifi_losses=%u sessions=%u tx_saved=%u tx_pending=%u tx_save_error=%u\n",
           esp_timer_get_time()/1000,config.call[0]?"gate":config.ssid[0]?"wifi":"local",
           stats.rx,1000ULL*stats.audio_seconds,stats.peak,stats.audio_errors,stats.wifi,stats.wifi_error,
           state[stats.is],stats.good,stats.bad,stats.blocked,stats.duplicates,stats.dropped,stats.sent,
           config.call[0] ? config.call : "-",position[0]!=0,stats.positions,stats.reports,
           stats.chip,stats.rssi,esp_app_get_description()->version,stats.rms,stats.clip_ppm,stats.dcd,stats.idle,tuning.noise,
           stats.hid,stats.ptt,stats.tx_active,stats.tx,stats.tx_err,stats.bench,stats.bench_ok,
           stats.tx_stage,stats.usb_rc,stats.underruns,
           stats.approved,stats.rejected,reasons[stats.last_reason],rf_reasons[stats.rf_reason],
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),ip, (unsigned)admin_running(),(unsigned)admin_http(),
           (unsigned)firmware_ota(),(unsigned)stats.publish_telemetry,stats.telemetry,
           (unsigned)stats.updating,tuning.amplitude,tuning.lead_ms,tuning.tail_ms,
           stats.usb_starts,stats.wifi_losses,stats.sessions,(unsigned)stats.tx_saved,
           (unsigned)stats.tx_pending,(unsigned)stats.tx_save_error);
    fflush(stdout);
}

static bool radio_command(const char *arg)
{
    if (!strcmp(arg,"PING")) return renew_supervision();
    if (!strcmp(arg,"OFF")) return set_autonomous(false);
    if (stats.testing || stats.updating || radio_in_use || stats.ptt || stats.tx_active || auto_configured()) return false;
    if (!strcmp(arg,"BENCH AIOC-UNPLUGGED-FROM-RADIO")) return change_mode(BENCH);
    if (!strcmp(arg,"LOAD 50OHM SUPERVISED") && tuning.noise) return change_mode(LOAD_TEST);
    if (!strcmp(arg,"LIVE SUPERVISED DIRECT")) return change_mode(TWO_WAY);
    return tune_from_text(arg);
}

bool tune_from_text(const char *arg)
{
    if (stats.updating || radio_in_use || stats.ptt || stats.tx_active || auto_configured()) return false;
    unsigned v[4];
    if (!parse_tuning(arg,v)) return false;
    tuning.amplitude=v[0];
    tuning.lead_ms=v[1];
    tuning.tail_ms=v[2];
    if (v[3]!=tuning.noise) {
        stats.quiet_peak=stats.learned=0;
        tuning.noise=v[3];
    }
    signal_busy(1500);
    return true;
}

bool save_access(const access_t *keys)
{
    return nvs_set_blob(nvs,"web1",keys,sizeof *keys)==ESP_OK && nvs_commit(nvs)==ESP_OK;
}

static bool credentials(const char *arg)
{
    if (!strcmp(arg,"OFF")) {
        esp_err_t e=nvs_erase_key(nvs,"web1");
        return (e==ESP_OK || e==ESP_ERR_NVS_NOT_FOUND) && nvs_commit(nvs)==ESP_OK;
    }
    if (!stats.wifi) return false;
    if (!strcmp(arg,PANEL_HTTP))
        return nvs_set_blob(nvs,"web1",PANEL_HTTP,sizeof PANEL_HTTP)==ESP_OK && nvs_commit(nvs)==ESP_OK;
    access_t keys;
    if (strlen(arg)!=sizeof keys*2+9 || arg[8]!=' ') return false;
    uint8_t *bytes=(uint8_t *)&keys;
    for (unsigned i=0;i<sizeof keys;i++) {
        int a=nibble(arg[9+i*2]),b=nibble(arg[10+i*2]);
        if (a<0 || b<0) return false;
        bytes[i]=(a<<4)|b;
    }
    char crc[9];
    snprintf(crc,sizeof crc,"%08x",(unsigned)esp_rom_crc32_le(0,bytes,sizeof keys));
    return !memcmp(crc,arg,8) && keys.cert_len && keys.cert_len<=sizeof keys.cert &&
        keys.key_len && keys.key_len<=sizeof keys.key && save_access(&keys);
}

static void console(void *arg)
{
    static char line[1800];
    size_t n=0;
    for (;;) {
        char c;
        if (uart_read_bytes(UART_NUM_0,&c,1,portMAX_DELAY)!=1) continue;
        if (c=='\r') continue;
        if (c!='\n') {
            if (n<sizeof line) line[n++]=c;
            continue;
        }
        if (n && n<sizeof line && !memchr(line,0,n)) {
            line[n]=0;
            if (!strcmp(line,"IG?")) status();
            else if (!strcmp(line,"IG HEARD")) print_heard();
            else if (!strncmp(line,"IG TX ",6)) {
                bool ok=radio_command(line+6);
                printf("IG %s\n",ok ? "OK":"INVALID");
                fflush(stdout);
            }
            else if (!strncmp(line,"IG SET ",7) || !strncmp(line,"IG POS ",7) ||
                     !strncmp(line,"IG WEB ",7) || !strcmp(line,"IG TLM ON") ||
                     !strcmp(line,"IG TLM OFF") || !strcmp(line,"IG LOCAL")) {
                bool ok;
                if (stats.testing || stats.ptt || stats.tx_active || radio_in_use || stats.updating || auto_configured()) ok=false;
                else if (!strcmp(line,"IG LOCAL"))
                    ok=nvs_erase_all(nvs)==ESP_OK && nvs_commit(nvs)==ESP_OK;
                else if (!strncmp(line,"IG POS ",7)) ok=save_position(line+7);
                else if (!strncmp(line,"IG WEB ",7)) ok=credentials(line+7);
                else if (!strncmp(line,"IG TLM ",7)) {
                    profile_t p={config,options};
                    p.opts.telemetry=!strcmp(line+7,"ON");
                    ok=config.call[0] && write_profile("profile2",&p);
                }
                else ok=save_config(line+7);
                printf("IG %s\n",ok ? "SAVED" : "INVALID");
                fflush(stdout);
                if (ok) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                    esp_restart();
                }
            }
        }
        memset(line,0,sizeof line);
        n=0;
    }
}

void setup_config(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(nvs_open("igate",NVS_READWRITE,&nvs));
    profile_t p;
    // Consume a pending profile before trying it. A reset during the trial restores the old one.
    bool trial=read_profile("pending2",&p) && nvs_erase_key(nvs,"pending2")==ESP_OK && nvs_commit(nvs)==ESP_OK;
    if (trial || read_profile("profile2",&p)) {
        config=p.credentials;
        options=p.opts;
        check_profile(&p,position);
    } else {
        size_t n=sizeof config;
        if (nvs_get_blob(nvs,"cfg1",&config,&n)!=ESP_OK || n!=sizeof config || !config_ok(&config))
            memset(&config,0,sizeof config);
        n=sizeof options.spec;
        if (nvs_get_str(nvs,"pos1",options.spec,&n)!=ESP_OK || !make_position(position,config.call,options.spec))
            position[0]=options.spec[0]=0;
        uint8_t publish=0;
        options.telemetry=config.call[0] && nvs_get_u8(nvs,"tlm1",&publish)==ESP_OK && publish==1;
    }
    // Retain the old NVS/COM record size without reusing the legacy code.
    memset(config.reserved,0,sizeof config.reserved);
    stats.testing=trial;
    stats.publish_telemetry=options.telemetry;
    tx_settings=xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(tx_settings ? ESP_OK : ESP_ERR_NO_MEM);
    load_autonomous();
    admin_load(nvs);
    if (trial && xTaskCreate(check_connection,"profile",4096,NULL,3,NULL)!=pdPASS) esp_restart();
    init_location();
    stats.last_reason=INHIBIT;
    stats.chip=-999;
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0,3072,0,0,NULL,0));
    ESP_ERROR_CHECK(xTaskCreate(console,"settings",6144,NULL,3,NULL)==pdPASS?ESP_OK:ESP_ERR_NO_MEM);
}
