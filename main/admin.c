#include "admin.h"
#include "station.h"
#include <stdlib.h>
#include "version.h"
#include "radio.h"
#include "esp_https_server.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_netif.h"
#include "mdns.h"
#include <strings.h>
#include "esp_random.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include <stdio.h>
#include <string.h>

static access_t access_keys;
static httpd_handle_t server;
static bool enabled,cert_changed,plain_http;
static atomic_bool serving,panel_seen;
extern const unsigned char page[] asm("_binary_index_html_start");
extern const unsigned char leaflet_js[] asm("_binary_leaflet_js_gz_start");
extern const unsigned char leaflet_js_end[] asm("_binary_leaflet_js_gz_end");
extern const unsigned char leaflet_css[] asm("_binary_leaflet_css_gz_start");
extern const unsigned char leaflet_css_end[] asm("_binary_leaflet_css_gz_end");

void admin_load(nvs_handle_t h)
{
    size_t n=sizeof access_keys;
    bool found=nvs_get_blob(h,"web1",&access_keys,&n)==ESP_OK;
    // Only the explicit COM setting enables HTTP. Missing or invalid TLS data never does.
    plain_http=found && n==sizeof PANEL_HTTP && !memcmp(&access_keys,PANEL_HTTP,n);
    enabled=plain_http || (found && n==sizeof access_keys &&
        access_keys.key_len>0 && access_keys.key_len<=sizeof access_keys.key &&
        access_keys.cert_len>0 && access_keys.cert_len<=sizeof access_keys.cert);
}

bool admin_http(void) { return plain_http; }
bool admin_running(void) { return serving; }

void lan_address(char out[16])
{
    esp_netif_ip_info_t info;
    strcpy(out,"-");
    if (!stats.wifi) return;
    esp_netif_t *net=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (net && esp_netif_get_ip_info(net,&info)==ESP_OK)
        snprintf(out,16,IPSTR,IP2STR(&info.ip));
}

bool firmware_ota(void)
{
#if CONFIG_SECURE_SIGNED_ON_UPDATE && CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    return esp_ota_get_next_update_partition(NULL)!=NULL;
#else
    return false;
#endif
}

#define PANEL_HOST "igate"

static bool panel_origin(const char *host,const char *ip,const char *origin)
{
    const char *name=ip;
    if (!strcasecmp(host,PANEL_HOST ".local") ||
        !strcasecmp(host,plain_http ? PANEL_HOST ".local:80" : PANEL_HOST ".local:443"))
        name=PANEL_HOST ".local";
    char explicit_port[24],expected[32];
    snprintf(explicit_port,sizeof explicit_port,"%s:%d",name,plain_http ? 80 : 443);
    if (strcasecmp(host,name) && strcasecmp(host,explicit_port)) return false;
    snprintf(expected,sizeof expected,"%s://%s",plain_http ? "http" : "https",name);
    return !origin || !strcasecmp(origin,expected);
}

static bool on_lan(httpd_req_t *req)
{
    struct sockaddr_storage peer;
    socklen_t len=sizeof peer;
    esp_netif_ip_info_t info;
    esp_netif_t *net=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!stats.wifi || !net || esp_netif_get_ip_info(net,&info)!=ESP_OK ||
        !info.ip.addr || !info.netmask.addr ||
        getpeername(httpd_req_to_sockfd(req),(struct sockaddr *)&peer,&len)) return false;
    uint32_t addr;
    if (peer.ss_family==AF_INET) {
        addr=((struct sockaddr_in *)&peer)->sin_addr.s_addr;
    } else if (peer.ss_family==AF_INET6) {
        const struct in6_addr *ip=&((struct sockaddr_in6 *)&peer)->sin6_addr;
        if (!IN6_IS_ADDR_V4MAPPED(ip)) return false;
        memcpy(&addr,ip->s6_addr+12,sizeof addr);
    } else return false;
    if ((addr^info.ip.addr)&info.netmask.addr) return false;
    char host[24],origin[36],ip[16];
    snprintf(ip,sizeof ip,IPSTR,IP2STR(&info.ip));
    if (httpd_req_get_hdr_value_str(req,"Host",host,sizeof host)!=ESP_OK) return false;
    if (req->method!=HTTP_POST) return panel_origin(host,ip,NULL);
    // A cross-origin HTML form cannot supply this header. No CORS preflight is allowed.
    char action[2];
    if (httpd_req_get_hdr_value_str(req,"X-AIOCgate",action,sizeof action)!=ESP_OK ||
        strcmp(action,"1")) return false;
    if (!httpd_req_get_hdr_value_len(req,"Origin")) return panel_origin(host,ip,NULL);
    return httpd_req_get_hdr_value_str(req,"Origin",origin,sizeof origin)==ESP_OK &&
           panel_origin(host,ip,origin);
}

static esp_err_t json_status(httpd_req_t *req)
{
    char data[1600];
    httpd_resp_set_type(req,"application/json");
    int n=snprintf(data,sizeof data,
      "{\"call\":\"%s\",\"version\":\"%s\",\"up\":%lld,\"audio\":%u,\"wifi\":%u,\"is\":%u,"
      "\"audioSec\":%u,\"usbStarts\":%u,\"wifiLosses\":%u,\"sessions\":%u,"
      "\"peak\":%u,\"rms\":%u,\"clip\":%u,\"dcd\":%u,\"idle\":%u,\"errors\":%u,"
      "\"rxGain\":%u,\"decoderPeak\":%u,\"rxUnity\":%u,"
      "\"rx\":%u,\"bad\":%u,\"sent\":%u,\"blocked\":%u,\"duplicates\":0,\"lost\":%u,"
      "\"tx\":%u,\"mode\":%u,\"ptt\":%u,\"hid\":%u,\"txerr\":%u,\"decision\":\"%s\",\"rfReason\":\"%s\","
      "\"eligible\":%u,\"refused\":%u,\"chip\":%d,\"rssi\":%d,\"beacons\":%u,\"reports\":%u,"
      "\"telemetry\":%u,\"tlmOn\":%u,\"ota\":%u,\"level\":%u,\"lead\":%u,\"tail\":%u,"
      "\"autoTx\":%u,\"loud\":%u,\"quietPeak\":%u,\"learned\":%u,"
      "\"txSaved\":%u,\"txPending\":%u,\"txSaveError\":%u,"
      "\"rfId\":%u,\"rfSent\":%u,\"rfNext\":%u,"
      "\"testing\":%u,\"server\":\"%s\",\"fallback\":%u,\"recovering\":%u,\"recoveries\":%u,"
      "\"kissReady\":%u,\"digiTx\":%u,\"kissTx\":%u,\"kissConnected\":%u,\"rfPositions\":%u,"
      "\"noise\":%u,\"heap\":%u,\"stage\":%u,\"usb_rc\":%d,\"updating\":%u,\"heard\":[",
      config.call,esp_app_get_description()->version,tick_ms()/1000LL,stats.rx,stats.wifi,stats.is,
      stats.audio_seconds,stats.usb_starts,stats.wifi_losses,stats.sessions,
      stats.peak,stats.rms,stats.clip_ppm,stats.dcd,stats.idle,stats.audio_errors,
      stats.rx_gain,stats.decoder_peak,stats.rx_unity,stats.good,
      stats.bad,stats.sent,stats.blocked,stats.dropped,stats.tx,stats.tx_active,
      stats.ptt,stats.hid,stats.tx_err,reasons[stats.last_reason],rf_reasons[stats.rf_reason],stats.approved,stats.rejected,
      stats.chip,stats.rssi,stats.positions,stats.reports,stats.telemetry,(unsigned)stats.publish_telemetry,
      (unsigned)firmware_ota(),tuning.amplitude,tuning.lead_ms,tuning.tail_ms,
      (unsigned)stats.autonomous,stats.loud,stats.quiet_peak,stats.learned,
      (unsigned)stats.tx_saved,(unsigned)stats.tx_pending,(unsigned)stats.tx_save_error,
      stats.rf_id,stats.rf_sent,stats.rf_next,(unsigned)stats.testing,options.host[stats.is_server],
      stats.is_server,(unsigned)stats.recovering,stats.recoveries,(unsigned)stats.kiss_ready,stats.digi_tx,stats.kiss_tx,
      (unsigned)stats.kiss_connected,stats.rf_positions,tuning.noise,
      (unsigned)esp_get_minimum_free_heap_size(),stats.tx_stage,stats.usb_rc,(unsigned)stats.updating);
    if (n<0 || n>=sizeof data || httpd_resp_send_chunk(req,data,n)!=ESP_OK) return ESP_FAIL;
    station_t s;
    bool comma=false;
    for (unsigned i=0;i<HEARD_MAX;i++) {
        decision_t area;
        if (!heard_snapshot(&s,i,&area)) continue;
        int64_t now=tick_ms();
        n=snprintf(data,sizeof data,
            "%s{\"id\":\"%s\",\"count\":%u,\"path\":\"%s\",\"age\":%lld,"
            "\"lat\":%.6f,\"lon\":%.6f,\"local\":%u,\"direct\":%lld,\"distance\":%d,\"fixAge\":%lld,\"repeated\":%lld,\"online\":%lld,\"locality\":\"%s\"}",
            comma?",":"",s.call,s.count,s.path,s.heard?(now-s.heard)/1000:-1LL,s.lat,s.lon,(unsigned)(area==ACCEPT),
            s.direct?(now-s.direct)/1000:-1LL,station_distance(&s),s.fix?(now-s.fix)/1000:-1LL,
            s.repeated?(now-s.repeated)/1000:-1LL,s.internet?(now-s.internet)/1000:-1LL,reasons[area]);
        if (n<0 || n>=sizeof data || httpd_resp_send_chunk(req,data,n)!=ESP_OK) return ESP_FAIL;
        comma=true;
    }
    if (httpd_resp_send_chunk(req,"]}",2)!=ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req,NULL,0);
}

// Leave control and non-ASCII bytes visible in TNC2, without breaking the JSON stream.
static void quote_bytes(char *out,const char *s,size_t n)
{
    while (n--) {
        uint8_t c=*s++;
        if (c<32 || c>126) {
            snprintf(out,6,"\\\\x%02X",c);
            out+=5;
        } else {
            if (c=='"' || c=='\\') *out++='\\';
            *out++=c;
        }
    }
    *out=0;
}

static esp_err_t json_profile(httpd_req_t *req)
{
    char data[1024],model[5*sizeof options.model],comment[5*sizeof options.comment];
    const char *lat=strchr(options.spec,' ');
    quote_bytes(model,options.model,strlen(options.model));
    quote_bytes(comment,options.comment,strlen(options.comment));
    int n=snprintf(data,sizeof data,
      "{\"call\":\"%s\",\"lat\":\"%.8s\",\"lon\":\"%.9s\",\"model\":\"%s\",\"comment\":\"%s\","
      "\"host0\":\"%s\",\"port0\":%u,\"host1\":\"%s\",\"port1\":%u,"
      "\"tlm\":%u,\"minutes\":%u,\"digi\":%u,\"kiss\":%u}",
      config.call,lat?lat+1:"",lat?lat+10:"",model,comment,options.host[0],options.port[0],
      options.host[1],options.port[1],options.telemetry,options.rf_minutes,options.digi,options.kiss);
    httpd_resp_set_type(req,"application/json");
    return n>0 && (size_t)n<sizeof data ? httpd_resp_send(req,data,n):ESP_FAIL;
}

static esp_err_t json_activity(httpd_req_t *req)
{
    char buf[5*LINE_SIZE+160];
    int64_t now=tick_ms();
    httpd_resp_set_type(req,"application/json");
    if (httpd_resp_sendstr_chunk(req,"{\"log\":[")!=ESP_OK) return ESP_FAIL;
    for (unsigned i=0;i<LOG_SIZE;i++) {
        log_entry_t e;
        if (!read_log(i,&e)) break;
        int n=snprintf(buf,sizeof buf,"%s{\"age\":%lld,\"path\":\"%s\",\"reason\":\"%s\",\"line\":\"",
                   i?",":"",(now-e.at)/1000LL,e.path,e.reason);
        quote_bytes(buf+n,e.line,e.len);
        strcat(buf,"\"}");
        if (httpd_resp_sendstr_chunk(req,buf)!=ESP_OK) return ESP_FAIL;
    }
    if (httpd_resp_sendstr_chunk(req,"],\"mail\":[")!=ESP_OK) return ESP_FAIL;
    bool comma=false;
    for (unsigned i=0;i<INBOX_SIZE;i++) {
        mail_t m;
        if (!read_message(i,&m)) continue;
        char text[5*sizeof m.text];
        quote_bytes(text,m.text,strlen(m.text));
        snprintf(buf,sizeof buf,"%s{\"age\":%lld,\"peer\":\"%s\",\"rf\":%u,\"state\":%u,"
                 "\"ticket\":%u,\"attempts\":%u,\"id\":\"%s\",\"text\":\"%s\"}",
                 comma?",":"",(now-m.at)/1000LL,m.peer,m.rf,m.state,m.ticket,
                 m.state==RECEIVED?0:m.attempts,m.id,text);
        if (httpd_resp_sendstr_chunk(req,buf)!=ESP_OK) return ESP_FAIL;
        comma=true;
    }
    if (httpd_resp_sendstr_chunk(req,"],\"traffic\":[")!=ESP_OK) return ESP_FAIL;
    unsigned last=now/BUCKET_MS,start=last>=BUCKETS?last+1-BUCKETS:0;
    for (unsigned slot=start;slot<=last;slot+=24) {
        bucket_t b[24];
        unsigned count=last-slot+1;
        if (count>24) count=24;
        read_buckets(b,slot,count);
        int n=0;
        for (unsigned i=0;i<count;i++)
            n+=snprintf(buf+n,sizeof buf-n,"%s[%u,%u,%u]",slot+i>start?",":"",b[i].rx,b[i].sent,b[i].tx);
        if (httpd_resp_send_chunk(req,buf,n)!=ESP_OK) return ESP_FAIL;
    }
    if (httpd_resp_sendstr_chunk(req,"]}")!=ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req,NULL,0);
}

static bool mail_command(char *text)
{
    if (!strncmp(text,"CANCEL ",7)) {
        const char *n=text+7;
        if (!*n || strlen(n)>10 || n[strspn(n,"0123456789")]) return false;
        return pending_message((unsigned)strtoul(n,NULL,10),true);
    }
    if (strncmp(text,"IS\n",3) && strncmp(text,"RF\n",3)) return false;
    char *end=strchr(text+3,'\n');
    if (!end) return false;
    *end=0;
    return compose(text+3,end+1,*text=='R');
}

static bool receive_body(httpd_req_t *req, char *out, size_t count)
{
    while (count) {
        int n=httpd_req_recv(req,out,count);
        if (n<=0) return false;
        out+=n;
        count-=n;
    }
    return true;
}

static bool update_image(httpd_req_t *req)
{
    const esp_partition_t *part=esp_ota_get_next_update_partition(NULL);
    if (!part || req->content_len<4096 || req->content_len>part->size) return false;
    esp_ota_handle_t h;
    if (esp_ota_begin(part,OTA_WITH_SEQUENTIAL_WRITES,&h)!=ESP_OK) return false;
    char data[2048];
    size_t left=req->content_len;
    while (left) {
        size_t count=left>sizeof data?sizeof data:left;
        if (!receive_body(req,data,count) || esp_ota_write(h,data,count)!=ESP_OK) {
            esp_ota_abort(h);
            return false;
        }
        left-=count;
    }
    // ESP-IDF verifies the app signature against the running image in esp_ota_end.
    if (esp_ota_end(h)!=ESP_OK) return false;
    const esp_app_desc_t *old=esp_app_get_description();
    esp_app_desc_t next;
    if (esp_ota_get_partition_description(part,&next)!=ESP_OK ||
        strncmp(old->project_name,next.project_name,sizeof next.project_name) ||
        !memchr(next.version,0,sizeof next.version) || release_code(old->version)<0 ||
        release_code(next.version)<=release_code(old->version)) return false;
    return esp_ota_set_boot_partition(part)==ESP_OK;
}

// Only the tab which started TX may extend its six-second supervision window.
static esp_err_t web_tx(httpd_req_t *req)
{
    static unsigned ticket;
    static char ping[14];
    char text[32]={0};
    if (!req->content_len || req->content_len>=sizeof text ||
        !receive_body(req,text,req->content_len) || strlen(text)!=req->content_len)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid command");
    if (ticket && !strcmp(text,ping) && web_ping(ticket)) return json_status(req);
    if (!strcmp(text,"RF TEST")) {
        if (radio_in_use || !queue_rf_test())
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"RF test unavailable");
        return httpd_resp_sendstr(req,"OK");
    }
    if (!strcmp(text,"AUTO RESUME") && set_autonomous(true)) {
        ticket=0;
        esp_err_t sent=httpd_resp_sendstr(req,"OK");
        if (sent!=ESP_OK) set_autonomous(false);
        return sent;
    }
    unsigned next=esp_random() | 1u;
    if (strcmp(text,"LIVE SUPERVISED DIRECT") || radio_in_use || !web_start(next))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"TX unavailable");
    ticket=next;
    snprintf(ping,sizeof ping,"PING %08x",ticket);
    esp_err_t result=httpd_resp_sendstr(req,ping);
    if (result!=ESP_OK) cancel_tx();
    return result;
}

static esp_err_t restart_node(httpd_req_t *req)
{
    char text[7];
    if (req->content_len!=sizeof text || !receive_body(req,text,sizeof text) ||
        memcmp(text,"RESTART",sizeof text) || stats.updating || stats.ptt || radio_in_use ||
        stats.tx_save_error || stats.tx_pending ||
        ((stats.tx_active || stats.tx_saved) && !(stats.autonomous && ready_to_gate() && idle_channel())))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Restart unavailable");
    stats.updating=true;
    if (radio_in_use || stats.ptt) {
        stats.updating=false;
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Radio busy");
    }
    cancel_tx();
    httpd_resp_sendstr(req,"OK");
    vTaskDelay(pdMS_TO_TICKS(700));
    esp_restart();
    return ESP_OK;
}

static esp_err_t handler(httpd_req_t *req)
{
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    httpd_resp_set_hdr(req,"X-Content-Type-Options","nosniff");
    httpd_resp_set_hdr(req,"Referrer-Policy","strict-origin-when-cross-origin");
    if (!on_lan(req)) return httpd_resp_send_err(req,HTTPD_403_FORBIDDEN,"LAN access only");
    bool js=!strcmp(req->uri,"/leaflet-1.9.4.js");
    if (js || !strcmp(req->uri,"/leaflet-1.9.4.css")) {
        const unsigned char *start=js?leaflet_js:leaflet_css;
        const unsigned char *end=js?leaflet_js_end:leaflet_css_end;
        httpd_resp_set_type(req,js?"text/javascript":"text/css");
        httpd_resp_set_hdr(req,"Content-Encoding","gzip");
        return httpd_resp_send(req,(const char *)start,end-start);
    }
    if (!strcmp(req->uri,"/")) {
        httpd_resp_set_hdr(req,"Content-Security-Policy",
            "default-src 'none'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data: https://tile.openstreetmap.org; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
        httpd_resp_set_type(req,"text/html; charset=utf-8");
        return httpd_resp_sendstr(req,(const char *)page);
    }
    if (!strcmp(req->uri,"/state")) {
        esp_err_t result=json_status(req);
        if (result==ESP_OK) panel_seen=true;
        return result;
    }
    if (!strcmp(req->uri,"/profile")) return json_profile(req);
    if (!strcmp(req->uri,"/activity")) return json_activity(req);
    if (stats.testing && strcmp(req->uri,"/stop"))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Checking profile");
    if (!strcmp(req->uri,"/message")) {
        char text[96]={0};
        if (!req->content_len || req->content_len>=sizeof text ||
            !receive_body(req,text,req->content_len) || strlen(text)!=req->content_len || !mail_command(text))
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Message unavailable");
        return httpd_resp_sendstr(req,"OK");
    }
    if (!strcmp(req->uri,"/tx")) return web_tx(req);
    if (!strcmp(req->uri,"/restart")) return restart_node(req);
    if (!strcmp(req->uri,"/stop")) {
        if (!set_autonomous(false))
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Check that TX stays off after restart");
        return httpd_resp_sendstr(req,stats.ptt?"Stopping TX":"RX");
    }
    if (stats.ptt || stats.tx_active || radio_in_use || stats.updating || auto_configured())
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Stop TX first.");
    if (!strcmp(req->uri,"/settings")) {
        char text[512]={0};
        if (!req->content_len || req->content_len>=sizeof text ||
            !receive_body(req,text,req->content_len) || strlen(text)!=req->content_len || !save_trial(text))
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid profile");
        stats.updating=true;
        httpd_resp_sendstr(req,"OK");
        vTaskDelay(pdMS_TO_TICKS(700));
        esp_restart();
        return ESP_OK;
    }
    if (!strcmp(req->uri,"/tune")) {
        char text[48]={0};
        if (!req->content_len || req->content_len>=sizeof text ||
            !receive_body(req,text,req->content_len) || strlen(text)!=req->content_len)
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid parameters");
        if (!strcmp(text,"RX AUTO") && stats.rx) stats.recalibrate=true;
        else if (!tune_from_text(text))
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid parameters");
        return httpd_resp_sendstr(req,"OK");
    }
    if (!strcmp(req->uri,"/update") && firmware_ota()) {
        stats.updating=true;
        cancel_tx();
        if (!stats.ptt && !radio_in_use && update_image(req)) {
            httpd_resp_sendstr(req,"OK");
            vTaskDelay(pdMS_TO_TICKS(700));
            esp_restart();
        }
        stats.updating=false;
        httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Update rejected");
        return ESP_FAIL;
    }
    return httpd_resp_send_err(req,HTTPD_404_NOT_FOUND,"Unavailable");
}

void admin_start(void)
{
    if (!enabled || serving) return;
    if (!plain_http && stats.updating && !cert_changed)
        cert_changed=add_panel_name(&access_keys,PANEL_HOST ".local");
    httpd_ssl_config_t cfg=HTTPD_SSL_CONFIG_DEFAULT();
    cfg.httpd.max_open_sockets=2;
    cfg.httpd.lru_purge_enable=true;
    cfg.httpd.recv_wait_timeout=6;
    cfg.httpd.send_wait_timeout=6;
    cfg.httpd.stack_size=14336;
    cfg.httpd.max_uri_handlers=14;
    if (plain_http) {
        cfg.transport_mode=HTTPD_SSL_TRANSPORT_INSECURE;
    } else {
        cfg.tls_handshake_timeout_ms=5000;
        cfg.servercert=access_keys.cert;
        cfg.servercert_len=access_keys.cert_len;
        cfg.prvtkey_pem=access_keys.key;
        cfg.prvtkey_len=access_keys.key_len;
    }
    if (httpd_ssl_start(&server,&cfg)!=ESP_OK) return;
    const char *paths[]={"/","/state","/profile","/activity","/leaflet-1.9.4.js","/leaflet-1.9.4.css","/message","/settings","/tune","/stop","/update","/tx","/restart"};
    for (unsigned i=0;i<sizeof paths/sizeof paths[0];i++) {
        httpd_uri_t u={.uri=paths[i],.method=i<6?HTTP_GET:HTTP_POST,.handler=handler};
        if (httpd_register_uri_handler(server,&u)!=ESP_OK) {
            httpd_ssl_stop(server);
            return;
        }
    }
    serving=true;
    // Keep the panel available by IP even when multicast discovery cannot start.
    if (mdns_init()==ESP_OK &&
        (mdns_hostname_set(PANEL_HOST)!=ESP_OK ||
         mdns_service_add("AIOCgate",plain_http ? "_http" : "_https","_tcp",plain_http ? 80 : 443,NULL,0)!=ESP_OK)) mdns_free();
}

static void trial(void *arg)
{
    (void)arg;
    for (unsigned i=0;i<90;i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (stats.rx && stats.audio_seconds>=12 && !stats.audio_errors &&
            stats.wifi && (!enabled || (serving && panel_seen)) && (!config.call[0] || stats.is==IS_UP)) {
            // Keep the old certificate in flash until a client has read /state over the new one.
            if (cert_changed && !save_access(&access_keys)) break;
            if (esp_ota_mark_app_valid_cancel_rollback()==ESP_OK) {
                stats.updating=false;
                vTaskDelete(NULL);
                return;
            }
            break;
        }
    }
    esp_ota_mark_app_invalid_rollback_and_reboot();
    esp_restart();
}

void ota_diagnostics(void)
{
    esp_ota_img_states_t state;
    if (firmware_ota() && esp_ota_get_state_partition(esp_ota_get_running_partition(),&state)==ESP_OK &&
        state==ESP_OTA_IMG_PENDING_VERIFY) {
        stats.updating=true;
        if (xTaskCreate(trial,"verify",4096,NULL,3,NULL)!=pdPASS) esp_restart();
    }
}
