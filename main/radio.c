#include "radio.h"
#include "freertos/task.h"

tuning_t tuning={.amplitude=2000,.lead_ms=300,.tail_ms=50};
atomic_bool lost,radio_in_use;

void rx_fault(void)
{
    bool resume=stats.autonomous && stats.tx_saved && !radio_in_use && !stats.ptt;
    cancel_tx();
    stats.hid=0;
    stats.idle=0;
    if (resume && stats.tx_saved && !stats.tx_save_error) {
        stats.recovering=true;
        stats.tx_pending=true;
    }
    lost=true;
}

void stream_event(uac2_host_device_handle_t h,uac2_host_device_event_t e,void *arg)
{
    (void)h;
    (void)arg;
    if (e==UAC2_HOST_DEVICE_EVENT_RX_DONE || e==UAC2_HOST_DEVICE_EVENT_TX_DONE) return;
    if (e!=UAC2_HOST_DEVICE_EVENT_DISCONNECTED) stats.audio_errors++;
    rx_fault();
}

typedef struct {
    uac2_host_device_handle_t tx;
    int64_t until;
    unsigned epoch;
} playback_t;

static bool allowed(playback_t *s)
{
    return !lost && stats.tx_active && tx_window_valid() && s->epoch==stats.tx_epoch && !stats.updating &&
           (stats.tx_active!=TWO_WAY || ready_to_gate()) && tick_ms()<s->until;
}

static bool checked(unsigned stage,esp_err_t rc)
{
    if (rc==ESP_OK) return true;
    stats.tx_stage=stage;
    stats.usb_rc=rc;
    return false;
}

static bool write_pcm(void *arg,const int16_t *pcm,size_t n)
{
    playback_t *s=arg;
    return allowed(s) && checked(8,uac2_host_device_write(s->tx,(const uint8_t *)pcm,n*2,50));
}

static bool drain(playback_t *s)
{
    uac2_host_buffer_status_t state;
    for (;;) {
        if (!allowed(s) || !checked(9,uac2_host_device_get_buffer_status(s->tx,&state))) return false;
        if (!state.ring_bytes) break;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    unsigned wait=state.in_flight_us/1000+12;
    if (wait>100) return false;
    vTaskDelay(pdMS_TO_TICKS(wait));
    if (!allowed(s) || !checked(9,uac2_host_device_get_buffer_status(s->tx,&state))) return false;
    stats.underruns=state.gap_bytes;
    return checked(9,state.gap_bytes ? ESP_FAIL : ESP_OK);
}

static bool key_and_play(playback_t *s,const job_t *job)
{
    if (!allowed(s)) return false;
    stats.ptt=1;
    bool ok=checked(7,uac2_aioc_ptt(s->tx,true));
    if (ok) {
        vTaskDelay(pdMS_TO_TICKS(20));
        ok=allowed(s) && afsk_via(config.call,job->info,job->info_len,job->addresses,job->addr_len,
                                  tuning.amplitude,tuning.lead_ms,tuning.tail_ms,write_pcm,s) && drain(s);
    }
    // Even a failed SET_REPORT can have reached the device before EP0 timed out.
    for (unsigned i=0;i<3;i++) {
        if (checked(10,uac2_aioc_ptt(s->tx,false))) {
            stats.ptt=0;
            return ok && i==0;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    stats.hid=0;
    return false;
}

bool radio_transmit(uac2_host_device_handle_t rx,uint8_t addr,job_t *job)
{
    if (!commit_job(job,false)) return false;
    radio_in_use=true;
    playback_t s={.epoch=job->epoch};
    const uac2_host_device_config_t cfg={.addr=addr,.iface_num=1,
        .buffer_size=7680,.callback=stream_event};
    const uac2_host_stream_config_t fmt={.channels=1,.bit_resolution=16,.sample_freq=48000};
    uac2_host_stream_info_t stream;
    uint32_t hz=0;
    stats.tx_stage=stats.underruns=0;
    stats.usb_rc=ESP_OK;
    // On S3, suspend retains the RX FIFO. Only stop releases it for TX.
    bool stopped=checked(1,uac2_host_device_stop(rx));
    bool opened=stopped && checked(2,uac2_host_device_open(&cfg,&s.tx));
    bool started=opened && checked(3,uac2_aioc_check(s.tx)) &&
                 checked(4,uac2_host_device_start(s.tx,&fmt));
    bool played=false;
    if (started && checked(5,uac2_host_device_get_stream_info(s.tx,&stream)) &&
        checked(5,stream.ep_addr==0x02 && stream.fb_ep_addr==0x82 && stream.sub_slot_size==2 ?
                ESP_OK : ESP_ERR_INVALID_RESPONSE) &&
        checked(6,uac2_host_device_get_sample_rate(s.tx,&hz)) &&
        checked(6,hz==48000 ? ESP_OK : ESP_ERR_INVALID_RESPONSE) &&
        tick_ms()-job->at<QUEUE_MS && commit_job(job,true)) {
        s.until=tick_ms()+3300;
        played=key_and_play(&s,job);
    }
    if (started && !checked(11,uac2_host_device_stop(s.tx))) played=false;
    if (opened && !checked(12,uac2_host_device_close(s.tx))) lost=true;
    if (!stopped || !checked(13,uac2_host_device_start(rx,&fmt)) ||
        !checked(14,uac2_host_device_get_sample_rate(rx,&hz)) ||
        !checked(14,hz==48000 ? ESP_OK : ESP_ERR_INVALID_RESPONSE)) lost=true;
    complete_job(job,played && !lost);
    radio_in_use=false;
    return true;
}
