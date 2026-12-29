// Real protocol and scheduler code, virtual clock, private sockets and no radio.
#define TEST_PROFILE
#include "board.h"
#include <strings.h>
static bool plain_http;
static bool admin_http(void) { return plain_http; }
#include "panel_origin.h"
#include "profile.c"
#include <errno.h>
#include <stdlib.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

tuning_t tuning={.noise=120};
enum { ESP_OK=0,ESP_FAIL=-1,nvs=1 };
typedef int esp_err_t;
static profile_t flash[2];
static bool rebooted,available;
static int nvs_set_blob(int h,const char *key,const void *src,size_t size)
{
    assert(h==nvs && size==sizeof(profile_t));
    memcpy(&flash[!strcmp(key,"pending2")],src,size);
    return ESP_OK;
}
static int nvs_get_blob(int h,const char *key,void *dst,size_t *size)
{
    assert(h==nvs && *size==sizeof(profile_t));
    memcpy(dst,&flash[!strcmp(key,"pending2")],*size);
    return ESP_OK;
}
static int nvs_commit(int h) { assert(h==nvs); return 0; }
static void vTaskDelete(void *arg) { assert(!arg); }
static void esp_restart(void) { rebooted=true; }
static bool admin_running(void) { return available; }
#include "profile_trial.h"

typedef struct { char body[65536]; size_t used; } httpd_req_t;
static void httpd_resp_set_type(httpd_req_t *req,const char *s)
{
    assert(!strcmp(s,"application/json"));
    req->used=0;
}
static int httpd_resp_send_chunk(httpd_req_t *req,const char *data,size_t n)
{
    assert(req->used+n<sizeof req->body);
    if (n) memcpy(req->body+req->used,data,n);
    req->used+=n;
    req->body[req->used]=0;
    return ESP_OK;
}
#define httpd_resp_send httpd_resp_send_chunk
#define httpd_resp_sendstr_chunk(r,s) httpd_resp_send_chunk(r,s,strlen(s))
#include "web_features.h"

static bool local_client(uint32_t addr) { return addr==1; }
typedef struct { unsigned len; uint8_t bytes[AX_MAX]; } raw_t;
static raw_t packet;
static QueueHandle_t output=3;
static int pop_one(raw_t *out)
{
    if (!packet.len) return 0;
    *out=packet;
    packet.len=0;
    return 1;
}
#define xQueueReceive(q,out,ms) pop_one(out)
#include "kiss_client.h"
#undef xQueueReceive

// Exercise the real connect path with a different simulated pool address each time.
static unsigned lookups;
static struct sockaddr_in answer;
static struct addrinfo result;
static int resolve(const char *host,const char *port,const struct addrinfo *hints,struct addrinfo **out)
{
    assert(!strcmp(host,options.host[lookups%2]) && !strcmp(port,"14580"));
    assert(hints->ai_family==AF_INET && hints->ai_socktype==SOCK_STREAM);
    answer.sin_addr.s_addr=++lookups;
    result=(struct addrinfo){.ai_family=AF_INET,.ai_socktype=SOCK_STREAM,
        .ai_addrlen=sizeof answer,.ai_addr=(struct sockaddr *)&answer};
    *out=&result;
    return 0;
}
#define getaddrinfo resolve
#define freeaddrinfo(a) assert(a==&result)
#define socket(...) 12
#define close(fd) assert((fd)==12)
#define setsockopt(fd,level,name,val,len) ((void)(fd),(void)(level),(void)(name),(void)(val),(void)(len),0)
#define connect(fd,addr,len) (assert((fd)==12 && ((struct sockaddr_in *)(addr))->sin_addr.s_addr==lookups),0)
#define connect_is connect_pool
#include "resolve.h"
#undef connect_is
#undef connect
#undef setsockopt
#undef socket
#undef close
#undef freeaddrinfo
#undef getaddrinfo

static int primary,spare,open_fd;
static int connect_is(unsigned index)
{
    assert(!open_fd && index<2 && options.host[index][0]);
    if (!index && primary==-2) return -1;
    open_fd=(int)index+10;
    return open_fd;
}
int serve_is(int fd)
{
    assert(fd==10 || fd==11);
    int rc=fd==10?primary:spare;
    if (rc==1) vTaskDelay(16000);
    return rc==2?1:rc;
}
#define close(fd) do { assert((fd)==open_fd); open_fd=0; } while (0)
#include "servers.h"
#undef close

static void profiles(void)
{
    assert(!strcmp(options.host[0],"rotate.aprs2.net"));
    stats.wifi=1;
    for (unsigned i=0;i<4;i++) assert(connect_pool(i%2)==12 && lookups==i+1);
    puts("PASS: new DNS result on each primary and fallback connection");
    memset(config.reserved,0,sizeof config.reserved);
    strcpy(config.ssid,"demo");strcpy(config.password,"dummy-test");
    char setup[]="\n\nYO0GW-10\n\n4500.00N\n02500.00E\nVHF\nAIOC \"demo\"\neuro.aprs2.net\n14580\nnoam.aprs2.net\n14580\n1\n10\n3\n2";
    profile_t trial;
    plain_http=true;
    assert(save_trial(setup) && read_profile("pending2",&trial));
    assert(!strcmp(trial.credentials.password,config.password) && !trial.credentials.reserved[0]);
    assert(check_profile(&trial,position) && strstr(position,"AIOC \"demo\" VHF"));
    assert(trial.opts.rf_minutes==10 && trial.opts.telemetry && trial.opts.digi==3 && trial.opts.kiss==2);
    char change[]="\n\nYO0GW-10\n\n\n\nVHF\nAIOC\nnew.example\n14580\n\n14580\n0\n0\n0\n0";
    assert(save_trial(change) && !strcmp(flash[1].opts.host[0],"new.example"));
    char port[]="\n\nYO0GW-10\n\n\n\nVHF\nAIOC\neuro.aprs2.net\n14581\nnoam.aprs2.net\n14580\n0\n0\n0\n0";
    assert(save_trial(port) && flash[1].opts.port[0]==14581);
    char bad[]="\n\nYO0GW-10\n\n\n\nVHF\nAIOC\neuro.aprs2.net\n14580\nnoam.aprs2.net\n14580\n0\n5\n0\n0";
    assert(!save_trial(bad));
    char changed[]="lab\nsecond-pass\nYO0GG-7\n\n\n\nVHF\nAIOC\nprimary.example\n1234\nspare.example\n14580\n0\n0\n0\n1";
    char password_only[]="\nsecond-pass\nYO0GG-7\n\n\n\nVHF\nAIOC\nprimary.example\n1234\nspare.example\n14580\n0\n0\n0\n1";
    assert(!save_trial(changed) && !save_trial(password_only));
    assert(!strcmp(flash[1].credentials.password,"dummy-test"));
    plain_http=false;
    assert(save_trial(changed) && !strcmp(flash[1].credentials.call,"YO0GG-7") &&
           !strcmp(flash[1].credentials.password,"second-pass") && flash[1].opts.port[0]==1234);
    stats.testing=true;
    stats.wifi=1;stats.is=IS_UP;
    options=trial.opts;
    check_connection(NULL);
    assert(rebooted && !flash[0].credentials.call[0] && stats.testing);
    available=true;rebooted=false;
    check_connection(NULL);
    assert(!rebooted && !stats.testing && !memcmp(&trial,flash,sizeof trial));
    httpd_req_t req;
    assert(json_profile(&req)==ESP_OK && !strstr(req.body,config.password) && !strstr(req.body,"\"code\""));
    assert(strstr(req.body,"AIOC \\\"demo\\\"") && strstr(req.body,"\"minutes\":10"));
    printf("PROFILE %s\n",req.body);
    spare=1;
    for (primary=-2;primary<=2;primary++) {
        assert(try_servers()==1 && stats.is_server==(primary==1?0u:1u));
    }
    primary=spare=-1;assert(try_servers()==-1);
    options.host[1][0]=0;
    assert(try_servers()==-1 && !stats.is_server && !open_fd);
    options=trial.opts;
    puts("PASS: profile retention, public fields, fallback host, trial success and rollback on failure");
}

static void expect(int fd,const char *line)
{
    char s[512]={0};
    ssize_t n=recv(fd,s,sizeof s-1,MSG_DONTWAIT);
    assert(n==(int)strlen(line) && !strcmp(line,s));
}

static void messaging(void)
{
    options.rf_minutes=0;
    int fd[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,fd));
    assert(!compose(config.call,"hello",false) && !compose("YO0MOB-7","hello\n",false));
    assert(!compose("YO0ABC","x|{",false) && !compose("YO0ABC","   ",false));
    assert(!compose("YO0ABC","hello",true));
    char cmd[]="IS\nYO0MOB-7\nHello";
    assert(mail_command(cmd) && station_tick(fd[0]));
    expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :Hello{0001\r\n");
    INCOMING("YO0FAKE>APRS,TCPIP*,qAC,TEST::YO0GW-10 :ack0001");
    assert(pending_message(1,false));
    vTaskDelay(45000);
    assert(station_tick(fd[0]));
    expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :Hello{0001\r\n");
    INCOMING("YO0MOB-7>APRS,TCPIP*,qAC,TEST::YO0GW-10 :ack0001");
    mail_t m;
    assert(read_message(0,&m) && m.state==ACKED && m.attempts==2 && !pending_message(1,false));
    INCOMING("YO0MOB-7>APRS,TCPIP*,qAC,TEST::YO0GW-10 :Primit{33");
    assert(station_tick(fd[0]) && !used);
    expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :ack33\r\n");
    assert(receive_message("YO0MOB-7",":YO0GW-10 :Primit{33",false));
    assert(station_tick(fd[0]) && !read_message(2,&m));
    vTaskDelay(12000);
    assert(receive_message("YO0MOB-7",":YO0GW-10 :Primit{33",false) && station_tick(fd[0]));
    expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :ack33\r\n");
    assert(compose("YO0MOB-7","B",false) && station_tick(fd[0]));
    expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :B{0003\r\n");
    assert(receive_message("YO0MOB-7",":YO0GW-10 :rej0003",false));
    assert(read_message(2,&m) && m.state==REFUSED);
    assert(compose("YO0MOB-7","C",false));
    for (unsigned i=0;i<3;i++) {
        assert(station_tick(fd[0]));
        expect(fd[1],"YO0GW-10>APZAIG,TCPIP*::YO0MOB-7 :C{0004\r\n");
        vTaskDelay(i?90000:45000);
    }
    assert(station_tick(fd[0]) && read_message(3,&m) && m.state==TIMEOUT && m.attempts==3);
    close(fd[0]);close(fd[1]);
    stats.hid=stats.rx=stats.learned=stats.tx_saved=1;
    assert(auto_start());
    vTaskDelay(2000);
    assert(compose("YO0MOB-7","D",true) && station_tick(-1));
    job_t j;
    assert(next_job(&j) && j.kind==PERSONAL && !strcmp(j.info,":YO0MOB-7 :D{0005"));
    char cancel[]="CANCEL 5";
    assert(mail_command(cancel) && !commit_job(&j,false));
    assert(compose("YO0MOB-7","E",true) && station_tick(-1) && used);
    network_pause();
    assert(station_tick(-1) && !used && !pending_message(6,false));
    vTaskDelay(2000);
    assert(receive_message("YO0MOB-7",":YO0GW-10 :Direct{AB",true) && station_tick(-1));
    assert(next_job(&j) && !strcmp(j.info,":YO0MOB-7 :ackAB") && commit_job(&j,true));
    complete_job(&j,true);
    options.rf_minutes=30;
    assert(station_tick(-1) && !used);
    vTaskDelay(119999);
    assert(station_tick(-1) && !used);
    vTaskDelay(1);
    assert(station_tick(-1) && next_job(&j) && j.kind==RF_POSITION && strstr(j.info,"=4500.00NI02500.00E&"));
    assert(!strstr(j.info,"TCPIP") && !strchr(j.info,'\n') && commit_job(&j,true));
    complete_job(&j,true);
    assert(stats.rf_positions==1 && station_tick(-1) && !used);
    vTaskDelay(1799999);
    assert(station_tick(-1) && !used);
    vTaskDelay(1);
    assert(station_tick(-1) && next_job(&j) && j.kind==RF_POSITION && !used);
    puts("PASS: IS and RF messages, matching ACK and REJ, duplicate ACK, 3 tries, cancel, epoch and periodic position");
}

#include "afsk.h"
static unsigned decoded;
static const char binary[]=">abc\0\xff\x1c  \r\nsecond";
static void on_frame(const uint8_t *f,unsigned n)
{
    packet_t pkt;
    rf_meta_t m;
    if (inspect_packet(f,n,config.call,&pkt,&m)==ELIGIBLE) {
        if (m.raw_len==sizeof binary-1) {
            const char expected[]="YO0MOB-7>APRS,YO0GW-10*,WIDE2-1,qAO,YO0GW-10:>abc\0\xff\x1c  \r\n";
            assert(!memcmp(m.info,binary,m.raw_len));
            assert(pkt.len==sizeof expected-1 && !memcmp(pkt.line,expected,pkt.len));
        } else assert(strstr(pkt.line,"YO0MOB-7>APRS,YO0GW-10*,WIDE2-1,qAO,YO0GW-10:>Test"));
        decoded++;
    }
}
static bool play(void *arg,const int16_t *pcm,size_t n)
{
    (void)arg;
    for (size_t i=0;i<n;i++) afsk_sample(pcm[i]);
    return true;
}
static void fill(uint8_t *frame,const char *src,const char *via)
{
    pack_address(frame,"APRS",false);
    pack_address(frame+7,src,false);
    pack_address(frame+14,via,false);
    pack_address(frame+21,"WIDE2-1",true);
    frame[20]&=0x7f;
    frame[28]=3;frame[29]=0xf0;
    memcpy(frame+30,">Test",5);
    unsigned crc=~ax25_crc(frame,35);
    frame[35]=crc;frame[36]=crc>>8;
}
static unsigned seen;
static void binary_digi(void)
{
    uint8_t f[30+sizeof binary-1+2];
    fill(f,"YO0MOB-7","WIDE1-1");
    memcpy(f+30,binary,sizeof binary-1);
    unsigned crc=~ax25_crc(f,sizeof f-2);
    f[sizeof f-2]=crc;
    f[sizeof f-1]=crc>>8;
    rf_meta_t m;
    job_t j;
    assert(inspect_packet(f,sizeof f,config.call,NULL,&m)==ELIGIBLE);
    assert(digi_job(f,&m,config.call,1,&j) && j.info_len==sizeof binary-1);
    route_t r={0};
    j.at=100;
    tx_started(&r,&j,100);
    assert(recheck(&r,&j,101)==REPEAT);
    j.info[5]^=1;
    assert(recheck(&r,&j,101)==ACCEPT);
    j.info[5]^=1;
    unsigned before=decoded;
    afsk_reset();
    assert(afsk_via(config.call,j.info,j.info_len,j.addresses,j.addr_len,2000,300,50,play,NULL));
    for (int i=0;i<800;i++) afsk_sample(0);
    assert(decoded==before+1);
    pack_address(f+7,config.call,false);
    assert(kiss_job(f,30+m.info_len,config.call,&j) && j.info_len==m.info_len);
    assert(!memcmp(j.info,binary,j.info_len));
    assert(!kiss_job(f,sizeof f-2,config.call,&j));
    puts("PASS: binary KISS and digipeating, full AX.25 information, first line on IS, exact repeat check");
}
static void collect(const uint8_t *f,unsigned n)
{
    assert(n==3 && f[0]==0xc0 && f[1]==0xdb && f[2]==0);
    seen++;
}
static void routing(void)
{
    vTaskDelay(31000);
    uint8_t f[37],enc[KISS_MAX];
    fill(f,"YO0MOB-7","WIDE1-1");
    rf_meta_t m;
    assert(inspect_packet(f,sizeof f,config.call,NULL,&m)==ELIGIBLE);
    job_t job;
    assert(!digi_job(f,&m,config.call,0,&job) && !digi_job(f,&m,config.call,2,&job));
    assert(digi_job(f,&m,config.call,1,&job));
    assert(!kiss_job(f,35,config.call,&job));
    receive_frame(f,sizeof f);
    assert(used==1 && queued==1);
    vTaskDelay(1000);
    assert(next_job(&job) && job.kind==DIGI && commit_job(&job,true));
    afsk_reset();
    assert(afsk_via(config.call,job.info,job.info_len,job.addresses,job.addr_len,2000,300,50,play,NULL));
    for (int i=0;i<800;i++) afsk_sample(0);
    assert(decoded);
    complete_job(&job,true);
    assert(stats.digi_tx==1);
    receive_frame(f,sizeof f);
    assert(!used && stats.last_reason==REPEAT);
    fill(f,"YO0MOB-7",config.call);
    assert(inspect_packet(f,sizeof f,config.call,NULL,&m)==ELIGIBLE && digi_job(f,&m,config.call,2,&job));
    m.repeated=true;assert(!digi_job(f,&m,config.call,3,&job));
    fill(f,config.call,"WIDE1-1");
    assert(kiss_job(f,35,config.call,&job) && job.kind==KISS_DATA);
    f[28]=1;assert(!kiss_job(f,35,config.call,&job));f[28]=3;
    f[30]='}';assert(!kiss_job(f,35,config.call,&job));f[30]='>';
    kiss_reader_t k={0};
    uint8_t bad[]={0xc0,1,1,0xc0,0,0xdb,1,0xc0};
    kiss_feed(&k,bad,sizeof bad,collect);
    uint8_t data[]={0xc0,0xdb,0};
    unsigned bytes=kiss_encode(data,sizeof data,enc);
    assert(bytes==8 && kiss_encode(f,AX_MAX+1,enc)==0);
    for (unsigned i=0;i<bytes;i++) kiss_feed(&k,enc+i,1,collect);
    assert(seen==1);
    vTaskDelay(61000);
    int pair[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    bytes=kiss_encode(f,35,enc);
    assert(send(pair[1],enc,bytes,0)==(int)bytes);
    assert(!shutdown(pair[1],SHUT_WR));
    packet.len=35;memcpy(packet.bytes,f,35);
    serve_client(pair[0],1);
    uint8_t got[KISS_MAX];
    assert(recv(pair[1],got,sizeof got,MSG_DONTWAIT)==(int)bytes && !memcmp(got,enc,bytes));
    close(pair[1]);close(pair[0]);
    assert(!stats.kiss_connected && next_job(&job) && commit_job(&job,true));
    complete_job(&job,true);assert(stats.kiss_tx==1);
    options.kiss=1;from_client(f,35);assert(!used);
    cancel_tx();
    options.kiss=2;from_client(f,35);assert(!used);
    puts("PASS: KISS escaping, bidirectional socket, own source, RX-only, WIDE1-1, H bit, preserved path through PCM and direct-only digipeating");
}

int main(void)
{
    const char *ip="192.0.2.1";
    assert(panel_origin(ip,ip,NULL) && panel_origin("192.0.2.1:443",ip,"https://192.0.2.1"));
    assert(panel_origin("igate.local",ip,NULL) && panel_origin("IGATE.local:443",ip,"https://igate.local"));
    assert(!panel_origin("igate.local.example",ip,NULL) && !panel_origin("igate.local:80",ip,NULL));
    assert(!panel_origin("igate.local",ip,"http://igate.local") && !panel_origin(ip,ip,"https://igate.local"));
    assert(!panel_origin("igate.local",ip,"https://192.0.2.1") && !panel_origin(ip,ip,"null"));
    plain_http=true;
    assert(panel_origin(ip,ip,NULL) && panel_origin("192.0.2.1:80",ip,"http://192.0.2.1"));
    assert(panel_origin("igate.local",ip,NULL) && panel_origin("IGATE.local:80",ip,"http://igate.local"));
    assert(!panel_origin("igate.local.example",ip,NULL) && !panel_origin("igate.local:443",ip,NULL));
    assert(!panel_origin("igate.local",ip,"https://igate.local") && !panel_origin(ip,ip,"http://igate.local"));
    assert(!panel_origin("igate.local",ip,"http://192.0.2.1") && !panel_origin(ip,ip,"null"));
    plain_http=false;
    puts("PASS: LAN hostname, IP, port and origin match HTTP or HTTPS exclusively");
    gateway_init();
    profiles();
    messaging();
    routing();
    binary_digi();
    const char log[]="abc\"\\\x01\xff\0after  ";
    log_bytes("IS RX","invalid",log,sizeof log-1);
    httpd_req_t req;
    assert(json_activity(&req)==ESP_OK && strstr(req.body,"\\\\x01\\\\xFF\\\\x00after  ") && strstr(req.body,"ackAB"));
    printf("ACTIVITY %s\n",req.body);
    for (unsigned i=0;i<20;i++) log_packet("RX","valid",">test");
    log_entry_t e;
    assert(read_log(15,&e) && !strcmp(e.line,">test") && !read_log(16,&e));
    vTaskDelay(86400000);
    assert(json_activity(&req)==ESP_OK);
    printf("DAY %s\n",req.body);
    return 0;
}
