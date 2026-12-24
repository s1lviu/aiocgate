#include "kiss.h"
#include "station.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>

typedef struct { unsigned len; uint8_t bytes[AX_MAX]; } raw_t;
static QueueHandle_t output;

void kiss_forward(const uint8_t *frame,unsigned n)
{
    if (!stats.kiss_connected || !n || n>AX_MAX) return;
    raw_t raw={.len=n};
    memcpy(raw.bytes,frame,n);
    if (!xQueueSend(output,&raw,0)) log_packet("KISS","queue-full","RX");
}

static void from_client(const uint8_t *f,unsigned n)
{
    job_t job;
    if (options.kiss!=2 || !kiss_job(f,n,config.call,&job)) {
        log_packet("KISS","forbidden","TX");
        return;
    }
    queue_local(&job);
}

static bool local_client(uint32_t addr)
{
    esp_netif_ip_info_t info;
    esp_netif_t *net=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    return stats.wifi && net && esp_netif_get_ip_info(net,&info)==ESP_OK &&
           info.ip.addr && info.netmask.addr && !((addr^info.ip.addr)&info.netmask.addr);
}

static void serve_client(int fd,uint32_t addr)
{
    kiss_reader_t reader={0};
    uint8_t in[256],out[KISS_MAX];
    raw_t raw;
    xQueueReset(output);
    stats.kiss_connected=true;
    while (local_client(addr) && !stats.updating && !stats.testing) {
        int n=recv(fd,in,sizeof in,MSG_DONTWAIT);
        if (!n || (n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK && errno!=EINTR)) break;
        if (n>0) kiss_feed(&reader,in,n,from_client);
        if (xQueueReceive(output,&raw,pdMS_TO_TICKS(20))) {
            int len=kiss_encode(raw.bytes,raw.len,out);
            if (send(fd,out,len,MSG_DONTWAIT)!=len) break;
        }
    }
    stats.kiss_connected=false;
}

static void kiss_task(void *arg)
{
    (void)arg;
    const struct sockaddr_in local={.sin_family=AF_INET,.sin_port=htons(8001)};
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (!stats.wifi || stats.testing || stats.updating) continue;
        int server=socket(AF_INET,SOCK_STREAM,0);
        if (server<0) continue;
        if (!bind(server,(struct sockaddr *)&local,sizeof local) && !listen(server,1)) {
            stats.kiss_ready=true;
            while (stats.wifi) {
                struct sockaddr_in peer;
                socklen_t len=sizeof peer;
                int fd=accept(server,(struct sockaddr *)&peer,&len);
                if (fd<0) break;
                if (local_client(peer.sin_addr.s_addr)) serve_client(fd,peer.sin_addr.s_addr);
                close(fd);
            }
        }
        stats.kiss_ready=false;
        close(server);
    }
}

void kiss_start(void)
{
    output=xQueueCreate(4,sizeof(raw_t));
    if (output && xTaskCreate(kiss_task,"kiss",6144,NULL,3,NULL)!=pdPASS) vQueueDelete(output);
}
