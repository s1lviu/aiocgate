"""No serial port, credentials, or network access required."""
from contextlib import nullcontext, redirect_stdout
from io import StringIO
from unittest.mock import patch
import hashlib
from pathlib import Path
import struct
import sys
import zlib
from cryptography import x509
from cryptography.hazmat.primitives import serialization
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import configure as c

cmd,h=c.web_credentials("192.0.2.1")
prefix,op,crc,body=cmd.split()
assert prefix==b"IG" and op==b"WEB" and len(cmd)<1800
data=bytes.fromhex(body.decode())
assert len(data)==852 and zlib.crc32(data)==int(crc,16)
digest,cl,kl,cert,key=struct.unpack("<32sHH640s176s",data)
assert digest==bytes(32)
assert hashlib.sha256(cert[:cl]).hexdigest()==h
leaf=x509.load_der_x509_certificate(cert[:cl])
leaf.verify_directly_issued_by(leaf)
ip=leaf.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
assert ip.get_values_for_type(x509.DNSName)==["igate.local"]
assert str(ip.get_values_for_type(x509.IPAddress)[0])=="192.0.2.1"
assert leaf.public_key().public_numbers()==serialization.load_der_private_key(key[:kl],None).public_key().public_numbers()
assert c.web_credentials("192.0.2.1")[1]!=h

for action in [lambda:c.web_credentials("-"),lambda:c.beacon_command("YO0ABC-10","9000.01N","02400.00E"),
               lambda:c.encode("abc","short"),lambda:c.encode("","","YO0ABC-16")]:
    try: action()
    except ValueError: continue
    raise AssertionError("Invalid input accepted")
frame=c.encode("","","YO0ABC-10")
assert len(frame)==241 and bytes.fromhex(frame.split()[-1].decode())[-10:-4]==bytes(6)
assert c.beacon_command("YO0ABC-10","4500.00N","02400.00E").startswith(b"IG POS ")
print("PASS: profile, position, HTTPS certificate and backward-compatible UART wire format")

for choice,expected in [("18",b"IG WEB HTTP"),("16",b"IG WEB "),("17",b"IG WEB OFF")]:
    out=StringIO()
    current={"wifi":"1","ip":"192.0.2.1","web":"0"}
    after=dict(current,web="0" if choice=="17" else "1",http="1" if choice=="18" else "0")
    with patch.object(c,"connect",return_value=nullcontext(None)), patch.object(c,"status",side_effect=[current,after]), \
         patch.object(c,"request",return_value="IG SAVED") as sent, patch("time.sleep"), \
         patch.object(sys,"argv",["configure.py"]), patch("builtins.input",side_effect=[choice,"YES"]), \
         redirect_stdout(out), patch.object(sys.stdin,"isatty",return_value=True), patch.object(out,"isatty",return_value=True):
        c.main()
    command=sent.call_args.args[1]
    assert sent.call_count==1 and (command.startswith(expected) if choice=="16" else command==expected)
    assert ("http://igate.local/" in out.getvalue())==(choice=="18")
    assert ("https://igate.local/" in out.getvalue())==(choice=="16")
print("PASS: HTTP opt-in, optional HTTPS, dashboard off and matching setup URLs")
