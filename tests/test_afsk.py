"""Pass synthetic PCM through the ESP probe's actual demodulator on the host."""
import os
from array import array
from binascii import crc_hqx
from math import sin, tau
from pathlib import Path
from random import Random
from subprocess import check_output, run
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
rev = bytes(int(f"{i:08b}"[::-1], 2) for i in range(256))


def fcs(data):
    return (crc_hqx(data.translate(rev), 0xffff) ^ 0xffff).to_bytes(2, "big").translate(rev)


assert fcs(b"123456789") == b"\x6e\x90"


def signal(bad=False, skew=0, offset=0, noise=0, extra=b"", path="WIDE1", body=b">test~~~", ctl=3, pid=240, gain=1.0):
    address = bytes(c << 1 for c in b"APRS  pN0CALL0"+path.ljust(6).encode()) + b"\x63"
    frame = address + bytes([ctl,pid]) + body + extra
    data = frame + fcs(frame)
    if bad:
        data = data[:-1] + bytes([data[-1] ^ 1])
    bits = "".join(f"{c:08b}"[::-1] for c in data).replace("11111", "111110")
    bits = "01111110"*16 + bits + "01111110"*3
    rng = Random(31)
    pcm = array("h", [0]*offset)
    tone, phase, t = False, 0.9, 0
    for bit in bits:
        tone ^= bit == "0"
        t += 40*(1+skew)
        for _ in range(round(t)):
            pcm.append(int(330 + 6000*(gain if tone else 1.0)*sin(phase) + rng.uniform(-noise,noise)))
            phase += tau*(1200 if tone else 2200)/48000
        t -= round(t)
    return pcm.tobytes()


main = r"""
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "gate.h"
#include "afsk.h"
static unsigned good,bad;
static void on_frame(const uint8_t *frame,unsigned len) {
    packet_t packet;
    const char *line=packet.line;
    result_t r=inspect_packet(frame,len,"YO0XYZ-10",&packet,NULL);
    if (r==ELIGIBLE) {
        good++;
        assert(!strncmp(line,"N0CALL>APRS,WIDE1-1,qAO,YO0XYZ-10:>test~~~",
                        strlen("N0CALL>APRS,WIDE1-1,qAO,YO0XYZ-10:>test~~~")));
        assert(strpbrk(line,"\r\n")==line+strlen(line)-2);
        assert(!strcmp(line+strlen(line)-2,"\r\n"));
    } else if (r==BAD_FCS) bad++;
}
int main(void) {
    rx_level_t level={0};
    int16_t pcm[RX_SAMPLES];
    size_t n;
    while ((n=fread(pcm,sizeof *pcm,RX_SAMPLES,stdin))) {
        memset(pcm+n,0,(RX_SAMPLES-n)*sizeof *pcm);
        rx_level(&level,pcm);
        for (size_t i=0;i<n;i++) afsk_sample(pcm[i]);
    }
    printf("%u %u",good,bad);
}
"""
with TemporaryDirectory(dir=root) as tmp:
    exe = tmp + "/demod"
    run([os.environ.get("CC","cc"), "-O2", "-Wall", "-Werror", "-fsanitize=undefined",
         "-I", root/"main", root/"main/gate.c", "-x", "c", "-", "-lm", "-o", exe],
        input=main, text=True, check=True)
    stream = b"".join(signal(offset=i, noise=1800, skew=(i-20)*0.00005) for i in range(40))
    refused = b"".join(signal(path=p) for p in ("TCPIP","TCPXX","NOGATE","RFONLY"))
    refused += b"".join(signal(body=d) for d in (
        b"?APRS?", b"}AB1C>APRS,TCPIP*:>bad", b"}AB1C>APRS,NOGATE:>bad",
        b"}AB1C>APRS:}CD2EF>APRS,TCPXX:>bad",b"}AB1C>APRS,qAR,AB1C:>bad",
        b"}bad",b"\r\n",b"?IGATE?\r\n",b">"+b"a"*256))
    refused += signal(ctl=0x13) + signal(pid=0x01)
    third=signal(body=b"}N0CALL>APRS,WIDE1-1:>test~~~")
    tails = b"".join(signal(extra=end) for end in (b"\r",b"\n",b"\r\n",b"\r\r\n",
                     b"\rjunk", b"\njunk", b"\r\nN0CALL>APRS:injected"))
    for data, expected in [(tails,b"7 0"),(stream, b"40 0"), (signal(bad=True), b"0 1"),
                           (signal(extra=b"~"*248), b"1 0"), (bytes(96000), b"0 0"),
                           (refused, b"0 0"), (third, b"1 0")]:
        actual = check_output([exe], input=data)
        print(actual, "expected", expected)
        assert actual == expected

    weak=array("h", (-96+16*round(x/640) for x in array("h",signal())))
    strong=array("h", (x*5 for x in array("h",signal())))
    click=array("h",[32752]*88+[-96]*872)
    assert check_output([exe],input=(click+weak+strong+weak).tobytes())==b"3 0"

    for g in (0.18,0.25,0.4,1.0,2.5,4.0,4.8):
        stream=b"".join(signal(gain=g, offset=i,noise=1200,skew=(i-10)*.0001) for i in range(20))
        got=check_output([exe],input=stream).strip()
        print("1200/2200 amplitude ratio",g,got)
        assert got==b"20 0"
