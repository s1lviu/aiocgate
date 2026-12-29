#include "gate.h"
#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#define RELEASE esp_app_get_description()->version
#else
#define RELEASE "host"
#endif
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <errno.h>

bool send_text(int fd, const char *s)
{
    return send_bytes(fd,s,strlen(s));
}

bool send_bytes(int fd, const char *s,size_t n)
{
    while (n) {
        ssize_t sent=send(fd,s,n,0);
        if (sent<0 && errno==EINTR) continue;
        if (sent<=0) return false;
        n-=sent;
        s+=sent;
    }
    return true;
}

static bool read_line(int fd, char line[LINE_SIZE])
{
    for (size_t i=0; i<LINE_SIZE-1; i++) {
        char c;
        if (recv(fd,&c,1,0)!=1 || !c) return false;
        if (c=='\n') {
            if (i && line[i-1]=='\r') i--;
            line[i]=0;
            return i && line[0]=='#';
        }
        line[i]=c;
    }
    return false;
}

// Zero means the session failed, -1 means unverified, -2 an unexpected reply.
int login_is(int fd, const char *call)
{
    char line[LINE_SIZE];
    if (!station_id(call) || !read_line(fd,line)) return 0;
    // APRS-IS uses the licensed operator's base call. The login retains its SSID.
    unsigned code=0x73e2;
    for (unsigned i=0;call[i] && call[i]!='-';i++)
        code^=(unsigned)call[i] << ((i&1)?0:8);
    snprintf(line,sizeof line,"user %s pass %u vers AIOCgate %s\r\n",call,code&0x7fff,RELEASE);
    if (!send_text(fd,line)) return 0;
    for (int i=0; i<5 && read_line(fd,line); i++)
        if (!strncmp(line,"# logresp ",10)) return login_result(line,call);
    return 0;
}
