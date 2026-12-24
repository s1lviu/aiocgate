#include "station.h"
#include <errno.h>
#include <sys/socket.h>

static bool publish_due(int fd)
{
    static schedule_t schedule;
    int64_t now=esp_timer_get_time()/1000;
    report_kind kind=due(&schedule,now);
    if (kind==WAIT) return true;
    update_metrics(true);
    if (kind==POSITION) {
        char report[REPORT_LEN];
        if (!operational_position(report,position,ready_to_gate()) || !send_text(fd,report))
            return false;
        stats.positions++;
        log_packet("IS TX","sent",report);
    } else {
        char line[REPORT_LEN];
        if (!make_status(line,config.call,stats.chip,stats.rssi,now/60000,stats.rx,
                         stats.good,stats.sent,stats.audio_errors) || !send_text(fd,line)) return false;
        stats.reports++;
        log_packet("IS TX","sent",line);
    }
    reported(&schedule,kind,now);
    return true;
}

static bool telemetry_due(int fd)
{
    static unsigned last_rx,last_tx,last_err,part;
    static int64_t after;
    int64_t now=tick_ms();
    if (!stats.publish_telemetry || now<after || now<30000) return true;
    char msg[REPORT_LEN];
    if (stats.telemetry%24==0 && part<4) {
        if (!telemetry_definition(msg,config.call,part) || !send_text(fd,msg)) return false;
        log_packet("IS TX","sent",msg);
        part++;
        after=now+10000;
        return true;
    }
    unsigned rx=stats.good,tx=stats.tx,err=stats.audio_errors+stats.tx_err;
    update_metrics(true);
    if (!telemetry_sample(msg,config.call,stats.telemetry,stats.chip,stats.rssi,
                          rx-last_rx,tx-last_tx,err-last_err,stats.rx,ready_to_gate())) {
        after=now+60000;
        return true;
    }
    if (!send_text(fd,msg)) return false;
    log_packet("IS TX","sent",msg);
    last_rx=rx;
    last_tx=tx;
    last_err=err;
    stats.telemetry++;
    part=0;
    // Reserve four 10 s slots before each metadata refresh to keep samples 30 min apart.
    after=now+1800000-(stats.telemetry%24==0 ? 40000 : 0);
    return true;
}

static void session(int fd)
{
    uint32_t last_rx=now_ms();
    line_reader_t buffer={0};
    stats.sessions++;
    stats.is=IS_UP;
    while (stats.wifi && stats.is==IS_UP && now_ms()-last_rx<120000) {

        update_metrics(false);
        char data[512];
        ssize_t n=recv(fd,data,sizeof data,MSG_DONTWAIT);
        if (n>0) {
            last_rx=now_ms();
            feed_lines(&buffer,(uint8_t *)data,(size_t)n,incoming,NULL);
        }
        if (n==0 || (n<0 && errno!=EWOULDBLOCK && errno!=EAGAIN && errno!=EINTR)) break;
        if (!stats.testing && position[0] && !publish_due(fd)) break;
        if (!stats.testing && !telemetry_due(fd)) break;
        if (!station_tick(fd)) break;
        packet_t packet;
        if (!xQueueReceive(packets,&packet,pdMS_TO_TICKS(50))) continue;
        if (!stats.wifi || stats.is!=IS_UP || now_ms()-packet.when>5000) {
            stats.dropped++;
            log_packet("RF>IS","expired",packet.line);
        } else if (duplicate(&packet)) {
            stats.duplicates++;
            log_packet("RF>IS","duplicate",packet.line);
        } else if (!send_text(fd,packet.line)) {
            stats.dropped++;
            log_packet("RF>IS","failed",packet.line);
            break;
        } else { stats.sent++; log_packet("RF>IS","sent",packet.line); }
    }
}

int serve_is(int fd)
{
    stats.is=IS_LOGIN;
    int rc=login_is(fd,config.call);
    if (rc==1 && stats.wifi) session(fd);
    stats.is=rc==-2 ? IS_UNEXPECTED : rc<0 ? IS_REJECTED : IS_WAIT;
    network_pause();
    xQueueReset(packets);
    return rc;
}
