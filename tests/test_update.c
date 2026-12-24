// In-memory stub responses only. tests/release.py checks the real signature separately.
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "version.h"

typedef struct { size_t content_len,left; } httpd_req_t;
typedef struct { size_t size; } esp_partition_t;
typedef struct { char project_name[32],version[32]; } esp_app_desc_t;
typedef unsigned esp_ota_handle_t;
enum {ESP_OK=0,OTA_WITH_SEQUENTIAL_WRITES=1,IS_UP=3};
static esp_app_desc_t running={"aioc_igate","2.0.0-beta.6"},image;
static esp_partition_t slot={8192};
static bool available=true,bad_image,write_error,aborted,selected;
static size_t written;
static const esp_partition_t *esp_ota_get_next_update_partition(void *unused)
{
    assert(!unused);
    return available?&slot:NULL;
}
static int httpd_req_recv(httpd_req_t *req,char *out,size_t count)
{
    if (!req->left) return 0;
    if (count>117) count=117;
    if (count>req->left) count=req->left;
    memset(out,'X',count);
    req->left-=count;
    return (int)count;
}
static int esp_ota_begin(const esp_partition_t *p,int mode,esp_ota_handle_t *h)
{
    assert(p==&slot && mode==OTA_WITH_SEQUENTIAL_WRITES);
    *h=1;
    return 0;
}
static int esp_ota_write(esp_ota_handle_t h,const char *buf,size_t n)
{
    assert(h==1 && buf[0]=='X' && n && n<=2048 && written+n<=slot.size);
    written+=n;
    return write_error;
}
static int esp_ota_end(esp_ota_handle_t h) { assert(h==1 && !aborted); return bad_image; }
static void esp_ota_abort(esp_ota_handle_t h) { assert(h==1); aborted=true; }
static const esp_app_desc_t *esp_app_get_description(void) { return &running; }
static int esp_ota_get_partition_description(const esp_partition_t *p,esp_app_desc_t *out)
{
    assert(p==&slot);
    *out=image;
    return 0;
}
static int esp_ota_set_boot_partition(const esp_partition_t *p)
{
    assert(p==&slot && !aborted && !bad_image);
    selected=true;
    return 0;
}
static bool enabled=true,serving,panel_seen,commit_failure;
static unsigned seconds,confirmed,rollback,restart,writes;
static bool cert_changed,save_error;
static int access_keys;
static bool save_access(const int *keys) { assert(keys==&access_keys); writes++; return !save_error; }
static struct {unsigned rx,audio_seconds,audio_errors,wifi,is,updating;} stats;
static struct {char call[10];} config={"YO0GW-10"};
#define pdMS_TO_TICKS(x) (x)
static void vTaskDelay(int ms) { assert(ms==1000); seconds++; if (stats.rx) stats.audio_seconds++; }
static void vTaskDelete(void *task) { assert(!task); }
static int esp_ota_mark_app_valid_cancel_rollback(void) { confirmed++; return commit_failure; }
static void esp_ota_mark_app_invalid_rollback_and_reboot(void) { rollback++; }
static void esp_restart(void) { restart++; }
#include "ota_functions.h"

static void upload(size_t declared,size_t received,bool expect,bool expect_abort)
{
    selected=aborted=false;
    written=0;
    httpd_req_t req={declared,received};
    assert(update_image(&req)==expect && selected==expect && aborted==expect_abort);
    if (expect) assert(written==declared);
}

static void boot(unsigned fail)
{
    writes=seconds=confirmed=rollback=restart=0;
    cert_changed=fail!=9;
    save_error=fail==8;
    memset(&stats,0,sizeof stats);
    stats.rx=fail!=1;
    stats.wifi=fail!=2;
    stats.audio_errors=fail==3;
    stats.is=fail==4 ? 0 : IS_UP;
    serving=fail!=5;
    panel_seen=fail!=7;
    commit_failure=fail==6;
    stats.updating=1;
    trial(NULL);
    bool success=!fail || fail==9;
    bool ready=success || commit_failure || save_error;
    assert(seconds==(ready ? 12u : 90u));
    assert(writes==(ready && cert_changed));
    assert(confirmed==(success || commit_failure) && stats.updating==!success);
    assert(rollback==!success && restart==!success);
}

int main(void)
{
    image=(esp_app_desc_t){"aioc_igate","2.0.0-beta.7"};
    available=false;
    upload(4100,4100,false,false);
    available=true;
    upload(4095,4095,false,false);
    upload(8193,8193,false,false);
    upload(4100,2017,false,true);
    upload(4100,4099,false,true);
    write_error=true;
    upload(4100,4100,false,true);
    write_error=false;
    bad_image=true;
    upload(4100,4100,false,false);
    bad_image=false;
    upload(4100,4100,true,false);
    strcpy(image.project_name,"other");
    upload(4100,4100,false,false);
    image=running;
    upload(4100,4100,false,false);
    strcpy(image.version,"2.0.0-beta.5");
    upload(4100,4100,false,false);
    memset(image.version,'x',sizeof image.version);
    upload(4100,4100,false,false);
    for (unsigned i=0;i<10;i++) boot(i);
    puts("PASS: OTA logic with in-memory stubs, 12 upload cases and 10 trial decisions");
}
