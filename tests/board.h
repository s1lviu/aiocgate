// Host-only FreeRTOS stand-ins for the real gateway and APRS-IS session.
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "route.h"

static int64_t clock_us;
static int64_t esp_timer_get_time(void) { return clock_us; }
static uint32_t esp_random(void) { return 0; }
static void vTaskDelay(unsigned ms) { clock_us+=(int64_t)ms*1000; }
typedef int QueueHandle_t,SemaphoreHandle_t;
#define configASSERT assert
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(x) (x)
#define xSemaphoreCreateMutex() 1
static int xSemaphoreTake(int s,unsigned timeout) { assert(s); (void)timeout; return 1; }
#define xSemaphoreGive(s) assert(s)
#define xQueueCreate(n,s) 1
static job_t fifo[4];
static unsigned used,queued;
static packet_t rf[6];
static void (*on_poll)(void);
QueueHandle_t packets=2;
static void xQueueReset(int q)
{
    if (q==packets) queued=0;
    else used=0;
}
static int xQueueSend(int q,const void *data,int t)
{
    assert(!t);
    if (q==packets) {
        if (queued==6) return 0;
        rf[queued++]=*(const packet_t *)data;
    } else {
        if (used==4) return 0;
        fifo[used++]=*(const job_t *)data;
    }
    return 1;
}
#define xQueuePeek(q,j,t) (used ? (*(j)=fifo[0],1) : 0)
static int xQueueReceive(int q,void *out,int t)
{
    if (q==packets) {
        assert(t==50 && on_poll);
        on_poll();
        if (!queued) { vTaskDelay(t); return 0; }
        *(packet_t *)out=rf[0];
        memmove(rf,rf+1,--queued*sizeof *rf);
    } else {
        assert(q && !t && used);
        *(job_t *)out=fifo[0];
        memmove(fifo,fifo+1,--used*sizeof *fifo);
    }
    return 1;
}
#include "station.c"
#include "gateway.c"
#define INCOMING(text) incoming(text,sizeof(text)-1,NULL)
#ifndef TEST_PROFILE
options_t options;
#endif
void kiss_forward(const uint8_t *f,unsigned n) { (void)f; (void)n; }
stats_t stats;
config_t config={.call="YO0GW-10",.reserved="1234"};
char position[REPORT_LEN];
