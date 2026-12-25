#include "igate.h"
#include "afsk.h"
#include "radio.h"
#include "admin.h"
#include <math.h>
#include <string.h>
#include "usb/uac2_host.h"
#include "driver/rmt_tx.h"
#include "esp_intr_alloc.h"
#include "esp_system.h"
#include "freertos/task.h"
#include <stdlib.h>

#if !CONFIG_IDF_TARGET_ESP32S3 || CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE < 363
#error Select ESP32-S3 and allow the entire AIOC USB configuration descriptor.
#endif

stats_t stats;
QueueHandle_t packets;
static TaskHandle_t reader;


static void rgb_off(void)
{
    // One GRB word of zeros. The WS2812 on GPIO48 retains its color across a CPU reset.
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t encoder;
    const rmt_tx_channel_config_t tx={
        .gpio_num=GPIO_NUM_48,.clk_src=RMT_CLK_SRC_DEFAULT,.resolution_hz=10000000,
        .mem_block_symbols=64,.trans_queue_depth=1};
    const rmt_copy_encoder_config_t copy={};
    const rmt_transmit_config_t opts={0};
    rmt_symbol_word_t bits[24];
    for (int i=0; i<24; i++)
        bits[i]=(rmt_symbol_word_t){.level0=1,.duration0=4,.level1=0,.duration1=9};
    ESP_ERROR_CHECK(rmt_new_tx_channel(&tx,&chan));
    ESP_ERROR_CHECK(rmt_new_copy_encoder(&copy,&encoder));
    ESP_ERROR_CHECK(rmt_enable(chan));
    ESP_ERROR_CHECK(rmt_transmit(chan,encoder,bits,sizeof bits,&opts));
    ESP_ERROR_CHECK(rmt_tx_wait_all_done(chan,100));
    ESP_ERROR_CHECK(rmt_disable(chan));
    ESP_ERROR_CHECK(rmt_del_encoder(encoder));
    ESP_ERROR_CHECK(rmt_del_channel(chan));
}

static void on_frame(const uint8_t *f,unsigned len)
{
    receive_frame(f,len);
}

static void usb_daemon(void *arg)
{
    for (;;) {
        uint32_t flags;
        ESP_ERROR_CHECK(usb_host_lib_handle_events(portMAX_DELAY,&flags));
    }
}

static void attached(uint8_t addr, uint8_t iface, uac2_host_driver_event_t event, void *arg)
{
    if (event==UAC2_HOST_DRIVER_EVENT_RX_CONNECTED && iface==2)
        xTaskNotify(reader,addr,eSetValueWithOverwrite);
}

static void receive_audio(uac2_host_device_handle_t rx,uint8_t addr)
{
    static uac2_device_info_t info;
    uac2_host_stream_info_t active;
    const uac2_host_stream_config_t stream={.channels=1,.bit_resolution=16,.sample_freq=48000};
    uint32_t hz=0;
    if (uac2_host_device_get_info(rx,&info)!=ESP_OK ||
        info.vid!=0x1209 || info.pid!=0x7388) {
        stats.audio_errors++;
        return;
    }
    stats.rx_unity=uac2_aioc_rx_unity(rx)==ESP_OK;
    if (uac2_host_device_start(rx,&stream)!=ESP_OK ||
        uac2_host_device_get_stream_info(rx,&active)!=ESP_OK ||
        active.ep_addr!=0x81 || active.sub_slot_size!=2 ||
        uac2_host_device_get_sample_rate(rx,&hz)!=ESP_OK || hz!=48000) {
        stats.audio_errors++;
        return;
    }
    // Force an HDLC abort so a partial frame cannot span a USB disconnection.
    afsk_reset();
    int16_t pcm[RX_SAMPLES];
    unsigned filled=0, peak=0, frames=0, dropped=0;
    unsigned decoder_peak=0, gain=RX_UNITY;
    uint64_t energy=0;
    rx_level_t level={0};
    noise_profile_t baseline={0};
    stats.loud=stats.quiet_peak=stats.learned=0;
    unsigned saturated=0;
    signal_busy(1200);
    stats.hid=0;
    for (unsigned i=0;i<3 && !lost && !stats.hid;i++) {
        if (i) vTaskDelay(pdMS_TO_TICKS(150));
        if (uac2_aioc_ptt(rx,false)==ESP_OK) {
            stats.ptt=0;
            stats.hid=uac2_aioc_check(rx)==ESP_OK;
        }
    }
    if (stats.tx_pending && !stats.hid) { stats.audio_errors++; rx_fault(); }
    stats.usb_starts++;
    stats.rx=1;
    while (!lost) {
        uint32_t n=0;
        if (uac2_host_device_read(rx,(uint8_t *)pcm+filled,sizeof pcm-filled,&n,250)!=ESP_OK ||
            !n || n%2 || n>sizeof pcm-filled) {
            if (lost) break;
            stats.audio_errors++;
            rx_fault();
            break;
        }
        filled+=n;
        if (filled<sizeof pcm) continue;
        filled=0;
        if (stats.recalibrate && !stats.tx_active) {
            baseline=(noise_profile_t){0};
            level=(rx_level_t){0};
            tuning.noise=stats.learned=stats.quiet_peak=0;
            stats.recalibrate=false;
        }
        rx_window_t w=rx_level(&level,pcm);
        for (unsigned i=0;i<RX_SAMPLES;i++) afsk_sample(pcm[i]);
        stats.loud=(level.hold+49)/50;
        stats.dcd=demod.tone_busy;
        unsigned rms=(unsigned)sqrtf((float)w.energy/RX_SAMPLES);
        if (!tuning.noise && !stats.tx_active) {
            unsigned floor=learn_floor(&baseline,rms,w.peak,w.dc,w.varying);
            if (floor && !tuning.noise) {
                stats.quiet_peak=baseline.muted?baseline.peak:0;
                stats.learned=1;
                tuning.noise=floor;
                signal_busy(1500);
            }
        }
        if (stats.tx_active!=BENCH && rx_busy(tuning.noise,stats.quiet_peak,rms,w.peak,
                                              w.dc,w.varying,w.peak>=32440))
            signal_busy(350);
        stats.idle=idle_channel();
        frames+=RX_SAMPLES;
        energy+=w.energy;
        saturated+=w.clipped;
        if (w.peak>peak) peak=w.peak;
        unsigned adjusted=w.peak*level.gain/RX_UNITY;
        if (adjusted>=decoder_peak) {
            decoder_peak=adjusted;
            gain=level.gain;
        }
        if (stats.tx_pending && !lost) resume_if_ready();
        job_t job;
        if (!lost && next_job(&job) && radio_transmit(rx,addr,&job)) {
            afsk_reset();
            level.hot=level.gain=0;
            dropped=0;
        }
        if (frames>=48000) {
            stats.rms=(unsigned)sqrtf((float)energy/frames);
            stats.clip_ppm=(uint32_t)(1000000ULL*saturated/frames);
            stats.rx_gain=gain;
            stats.decoder_peak=decoder_peak;
            decoder_peak=0;
            saturated=0;
            energy=0;
            frames-=48000;
            stats.audio_seconds++;
            stats.peak=peak;
            peak=0;
            uac2_host_buffer_status_t state;
            if (uac2_host_device_get_buffer_status(rx,&state)==ESP_OK &&
                state.dropped_bytes!=dropped) {
                stats.audio_errors++;
                rx_fault();
            }
        }
    }
    cancel_tx();
    tuning.noise=0;
    stats.learned=stats.quiet_peak=stats.loud=0;
    stats.rx_gain=stats.decoder_peak=stats.rx_unity=0;
    stats.hid=stats.rx=stats.idle=stats.peak=stats.rms=stats.clip_ppm=0;
}

static void audio_task(void *arg)
{
    reader=xTaskGetCurrentTaskHandle();
    usb_host_config_t host={.intr_flags=ESP_INTR_FLAG_LEVEL1};
    ESP_ERROR_CHECK(usb_host_install(&host));
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(usb_daemon,"usb",4096,NULL,9,NULL,1)
                    ==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    uac2_host_driver_config_t driver={.create_background_task=true,
        .task_priority=8,.stack_size=6144,.core_id=1,.callback=attached};
    ESP_ERROR_CHECK(uac2_host_install(&driver));
    for (;;) {
        uint32_t address;
        if (!xTaskNotifyWait(0,UINT32_MAX,&address,pdMS_TO_TICKS(15000))) {
            // Recover from a device that was still booting during initial enumeration.
            if (usb_host_lib_set_root_port_power(false)==ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(350));
                if (usb_host_lib_set_root_port_power(true)!=ESP_OK) esp_restart();
            }
            continue;
        }
        lost=false;
        uac2_host_device_handle_t rx;
        uac2_host_device_config_t cfg={.addr=address,.iface_num=2,
            .buffer_size=12288,.callback=stream_event};
        if (uac2_host_device_open(&cfg,&rx)!=ESP_OK) { stats.audio_errors++; continue; }
        receive_audio(rx,address);
        if (uac2_host_device_close(rx)!=ESP_OK) esp_restart();
    }
}

void app_main(void)
{
    rgb_off();
    packets=xQueueCreate(6,sizeof(packet_t));
    ESP_ERROR_CHECK(packets ? ESP_OK : ESP_ERR_NO_MEM);
    gateway_init();
    setup_config();
    ota_diagnostics();
    start_network();
    ESP_ERROR_CHECK(xTaskCreatePinnedToCore(audio_task,"aioc",12288,NULL,6,NULL,1)
                    ==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
