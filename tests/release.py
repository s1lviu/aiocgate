"""Verify the shipped release offline. No serial port or private key required."""
from pathlib import Path
import hashlib
import gzip
import base64
import json
import re
import struct
import subprocess
import sys
import tempfile

source=Path(__file__).resolve().parents[1]
root=source/"dist"
commands=source/"build-ota/compile_commands.json"
if commands.is_file():
    dns=[item for item in json.loads(commands.read_text()) if item["file"].endswith("/lwip/src/core/dns.c")]
    assert len(dns)==1 and "-DDNS_MAX_TTL=0" in dns[0]["command"].split()
    print("PASS: lwIP DNS caching disabled in firmware build")
for entry in (root/"SHA256SUMS").read_text().splitlines():
    digest,name=entry.split()
    assert hashlib.sha256((root/name).read_bytes()).hexdigest()==digest
full=(root/"aioc-igate-s3-16mb.bin").read_bytes()
app=root/"aioc-igate-ota.bin"
version=re.search(r'set\(PROJECT_VER "([^"]+)"',(source/"CMakeLists.txt").read_text())[1]
assert app.read_bytes()[48:80].rstrip(b"\0").decode()==version
for ext,expected in (("js","20nQCchB9co0qIjJZRGuk2/Z9VM+kNiyxNV1lvTlZBo="),("css","p4NxAoJBhIIN+hmNHrzRCf9tD/miZyoHS5obTRR9BMY=")):
    compressed=(source/"main"/("leaflet."+ext+".gz")).read_bytes()
    assert compressed in app.read_bytes()
    assert base64.b64encode(hashlib.sha256(gzip.decompress(compressed)).digest()).decode()==expected
assert (source/"notices/Leaflet-1.9.4-LICENSE.txt").is_file()
install=root/"install"
assert len(full)==0x412000 and len(app.read_bytes())<=0x200000
layout=[(0,install/"bootloader.bin"),(0x8000,install/"partition-table.bin"),
        (0x10000,app),(0x410000,install/"ota_data_initial.bin")]
end=0
for offset,path in layout:
    assert offset>=end and full[end:offset]==b"\xff"*(offset-end)
    data=path.read_bytes()
    end=offset+len(data)
    assert full[offset:end]==data
assert end==len(full) and full[0x9000:0x10000]==b"\xff"*0x7000
table=(install/"partition-table.bin").read_bytes()
for i,(name,offset,size) in enumerate([("nvs",0x9000,0x6000),("phy_init",0xf000,0x1000),
        ("ota_0",0x10000,0x200000),("ota_1",0x210000,0x200000),("otadata",0x410000,0x2000)]):
    magic,kind,sub,at,n,label=struct.unpack_from("<HBBII16s",table,i*32)
    assert magic==0x50aa and at==offset and size==n and name.encode()==label.rstrip(b"\0")
assert (source/"main/index.html").read_bytes() in app.read_bytes()
def verify(path):
    return subprocess.run([sys.executable,"-m","espsecure","verify_signature","--version","2",
        "--keyfile",install/"public.pem",path],stdout=subprocess.PIPE,stderr=subprocess.STDOUT).returncode
assert verify(app)==0
with tempfile.TemporaryDirectory() as tmp:
    broken=Path(tmp)/"corrupt.bin"
    data=bytearray(app.read_bytes())
    data[4096]^=1
    broken.write_bytes(data)
    assert verify(broken)!=0
print("PASS: version, file hashes, offsets, partition sizes, clean NVS, web page, signature, corrupted file rejected")
