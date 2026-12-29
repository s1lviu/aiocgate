#include "igate.h"
#include "admin.h"
#include "kiss.h"
#include <stdio.h>
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "driver/temperature_sensor.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include <string.h>
#include <unistd.h>

static void wifi_event(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    if (base==IP_EVENT && event==IP_EVENT_STA_GOT_IP) {
        stats.wifi=1;
        stats.wifi_error=0;
    } else if ((base==WIFI_EVENT && event==WIFI_EVENT_STA_DISCONNECTED) ||
               (base==IP_EVENT && event==IP_EVENT_STA_LOST_IP)) {
        if (atomic_exchange(&stats.wifi,0)) stats.wifi_losses++;
        if (base==WIFI_EVENT) stats.wifi_error=((wifi_event_sta_disconnected_t *)data)->reason;
        if (config.call[0]) stats.is=IS_WAIT;
    }
}

static int connect_is(unsigned index)
{
    const struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_STREAM};
    struct addrinfo *addr=NULL;
    char port[6];
    snprintf(port,sizeof port,"%u",options.port[index]);
    if (getaddrinfo(options.host[index],port,&hints,&addr)!=0) return -1;
    int fd=-1;
    for (const struct addrinfo *a=addr; a && stats.wifi; a=a->ai_next) {
        fd=socket(a->ai_family,a->ai_socktype,0);
        if (fd<0) continue;
        struct timeval timeout={.tv_sec=8};
        int yes=1;
        if (!setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout) &&
            !setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout) &&
            !setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&yes,sizeof yes) &&
            !connect(fd,a->ai_addr,a->ai_addrlen)) break;
        close(fd);
        fd=-1;
    }
    freeaddrinfo(addr);
    return fd;
}

static temperature_sensor_handle_t sensor;

void update_metrics(bool force)
{
    static int64_t next;
    if (!force && (!admin_running() || tick_ms()<next)) return;
    next=tick_ms()+5000;
    int dbm;
    float c;
    stats.rssi=esp_wifi_sta_get_rssi(&dbm)==ESP_OK ? dbm : 0;
    stats.chip=sensor && temperature_sensor_get_celsius(sensor,&c)==ESP_OK &&
               c>=-10 && c<=80 ? (int)(c+(c<0 ? -0.5f : 0.5f)) : -999;
}

static int try_servers(void)
{
    bool refused=false;
    for (unsigned index=0;index<2 && stats.wifi && *options.host[index];index++) {
        stats.is_server=index;
        int fd=connect_is(index);
        if (fd<0) continue;
        int64_t start=tick_ms();
        int rc=serve_is(fd);
        close(fd);
        // A server immediately closing a verified session is not a usable primary.
        if (rc==1 && tick_ms()-start>=15000) return 1;
        refused|=rc<0;
    }
    return refused?-1:0;
}

static void network(void *arg)
{
    unsigned backoff=5;
    for (;;) {
        if (!stats.wifi) {
            esp_wifi_connect();
            for (int i=0; i<100 && !stats.wifi; i++) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        admin_start();
        update_metrics(false);
        if (!config.call[0]) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        int rc=try_servers();
        if (rc==1) backoff=5;
        unsigned delay=rc<0 ? 300 : backoff;
        for (unsigned i=0; i<delay && stats.wifi; i++) vTaskDelay(pdMS_TO_TICKS(1000));
        if (backoff<60) backoff*=2;
    }
}

void start_network(void)
{
    if (!config.ssid[0]) return;
    if (config.call[0]) {
        temperature_sensor_config_t tc=TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10,80);
        if (temperature_sensor_install(&tc,&sensor)==ESP_OK &&
            temperature_sensor_enable(sensor)!=ESP_OK) {
            temperature_sensor_uninstall(sensor);
            sensor=NULL;
        }
    }
    if (config.call[0]) stats.is=IS_WAIT;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_create_default_wifi_sta() ? ESP_OK : ESP_ERR_NO_MEM);
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL));
    wifi_config_t sta={0};
    memcpy(sta.sta.ssid,config.ssid,strlen(config.ssid));
    memcpy(sta.sta.password,config.password,strlen(config.password));
    sta.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
    sta.sta.sae_pwe_h2e=WPA3_SAE_PWE_BOTH;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&sta));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (options.kiss) kiss_start();
    ESP_ERROR_CHECK(xTaskCreate(network,"aprs-is",stats.updating ? 16384 : 10240,NULL,4,NULL)==pdPASS?ESP_OK:ESP_ERR_NO_MEM);
}
