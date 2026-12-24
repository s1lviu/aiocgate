"""Offline test against Dire Wolf's gen_packets and atest, no audio devices."""
from collections import Counter
import os
from pathlib import Path
from subprocess import check_output, run, DEVNULL
from tempfile import TemporaryDirectory
import re
import sys
import wave

base=Path(__file__).resolve().parents[1]
bin_dir=Path(sys.argv[1]).resolve()

def read(p):
    with wave.open(str(p),"rb") as f:
        assert (f.getframerate(),f.getsampwidth(),f.getnchannels())==(48000,2,1)
        return f.readframes(f.getnframes())

def write(p,data):
    with wave.open(str(p),"wb") as w:
        w.setparams((1,2,48000,0,"NONE","not compressed"))
        w.writeframes(data)

def reference(p):
    out=check_output([bin_dir/"atest","-F","0",p],stderr=DEVNULL)
    return re.findall(rb"\[0\] ([^\r\n\x1b]+)",out)

def parse_atest(data):
    data=re.sub(rb"\x1b\[[\d;]*[a-zA-Z]",b"",data)
    frames=[]
    for part in re.split(rb"(?m)^DECODED\[\d+\]",data)[1:]:
        rows=re.findall(rb"(?m)^  [\da-fA-F]{3}:  ((?:[\da-fA-F]{2} ){1,16})",part)
        frame=bytes.fromhex(b"".join(rows).decode())
        assert frame and len(frame)==int(re.search(rb"length = (\d+)",part)[1])
        frames.append(frame)
    assert len(frames)==int(re.search(rb"(\d+) packets? decoded",data)[1])
    return Counter(frames)
def report(dw,esp):
    common=sum((dw&esp).values())
    print("Dire Wolf",sum(dw.values()),"ESP C",sum(esp.values()),"identical",common,
          "only DW",sum((dw-esp).values()),"only ESP",sum((esp-dw).values()))

with TemporaryDirectory() as d:
    work=Path(d)
    m=work/"modem"
    run([os.environ.get("CC","cc"),"-O2","-Wall","-Wextra","-Werror","-fsanitize=address,undefined","-I",base/"main",
         base/"main/gate.c",base/"main/modem.c",base/"main/route.c",base/"tests/modem.c","-lm","-o",m],check=True)
    def decode(pcm):
        return check_output([m],input=pcm).replace(b",qAO,YO0RX-10:",b":").splitlines()
    def compare(p,expected,forwarded):
        a,b=reference(p),decode(read(p))
        print(p.name,"Dire Wolf",len(a),"ESP C",len(b),"blocked",b.count(b"[blocked]"),flush=True)
        assert a==expected and b==forwarded, (set(a)^set(expected),set(b)^set(forwarded))
    for path in sys.argv[2:]:
        src=Path(path).resolve()
        p=work/"recording.wav"
        # atest expects the data chunk immediately after fmt. Strip tags before comparison.
        run(["ffmpeg","-v","error","-nostdin","-y","-i",src,"-map","0:a:0","-ar","48000",
             "-ac","1","-c:a","pcm_s16le","-map_metadata","-1","-fflags","+bitexact",
             "-flags:a","+bitexact",p],check=True)
        a=parse_atest(check_output([bin_dir/"atest","-h","-F","0",p],stderr=DEVNULL))
        # A buffered read would hand the child offset 4096 instead of 44.
        with open(p,"rb",buffering=0) as f:
            assert f.read(44)[36:40]==b"data"
            b=Counter(bytes.fromhex(line) for line in check_output([m,"--frames"],stdin=f).decode().splitlines())
        print(src.name,end=" ")
        report(a,b)
    packets=[f"YO0RX-{i%9+1}>APRS,WIDE1-1:!4500.12N/02524.56E>sample {i:02}~~~".encode() for i in range(20)]
    src=work/"fixture.txt"
    wav=work/"reference.wav"
    pcm=bytearray()
    for i,line in enumerate(packets):
        src.write_bytes(line)
        run([bin_dir/"gen_packets","-r","48000","-a",str(10+i*4),"-o",wav,src],
            check=True,stdout=DEVNULL)
        pcm.extend(read(wav)+bytes(4800))
    write(wav,pcm)
    compare(wav,packets,packets)
    bodies=[b">APRS packet %02d"%i for i in range(20)]
    bodies.append(b">AIOCgate RF test 0123ABCD")
    bodies += [b"}YO0ABC>APRS,TCPIP,YO0TX-10*::YO0XYZ-7 :Hello{01",b">"+b"~"*255]
    wav=work/"encoder.wav"
    write(wav,b"".join(check_output([m,body])+bytes(4800) for body in bodies))
    expected=[b"YO0TX-10>APZAIG:"+b for b in bodies]
    compare(wav,expected,expected[:-2]+[b"[blocked]",expected[-1]])
    assert run([m,b">"+b"a"*256],stdout=DEVNULL).returncode==1
    assert run([m,b">abc\r\n"],stdout=DEVNULL).returncode==1
