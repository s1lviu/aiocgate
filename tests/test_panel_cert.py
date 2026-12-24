"""Run with the Mbed TLS source and native build directories from ESP-IDF 5.5.2."""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root))
import configure

src,build=map(Path,sys.argv[1:])
with tempfile.TemporaryDirectory() as tmp:
    Path(tmp,"esp_random.h").write_text("#include <stdlib.h>\n#define esp_fill_random arc4random_buf\n")
    lib=Path(tmp,"cert.so")
    subprocess.run([os.environ.get("CC","cc"),"-std=c11","-D_DEFAULT_SOURCE","-Wall","-Wextra","-Werror",
        "-shared","-fPIC","-I",tmp,"-I",src/"include",root/"main/panel_cert.c",
        build/"library/libmbedx509.a",build/"library/libmbedcrypto.a","-o",lib],check=True)
    migrate=ctypes.CDLL(str(lib)).add_panel_name
    migrate.argtypes=[ctypes.c_void_p,ctypes.c_char_p]
    migrate.restype=ctypes.c_bool

    def upgrade(blob,expected):
        buf=ctypes.create_string_buffer(blob,len(blob))
        assert migrate(buf,b"igate.local")==expected
        if not expected:
            assert buf.raw==blob
        return buf.raw

    def credentials():
        return bytes.fromhex(configure.web_credentials("192.0.2.1")[0].split()[-1].decode())

    fmt="<32sHH640s176s"
    current=upgrade(credentials(),False)
    reserved,cl,kl,cert,key=struct.unpack(fmt,current)
    x=x509.load_der_x509_certificate(cert[:cl])
    private=serialization.load_der_private_key(key[:kl],None)
    addr=x.extensions.get_extension_for_class(x509.SubjectAlternativeName).value[0]
    old=(x509.CertificateBuilder().subject_name(x.subject).issuer_name(x.issuer)
        .public_key(x.public_key()).serial_number(x.serial_number)
        .not_valid_before(x.not_valid_before_utc).not_valid_after(x.not_valid_after_utc)
        .add_extension(x509.SubjectAlternativeName([addr]),False)
        .add_extension(x509.BasicConstraints(False,None),True)
        .add_extension(x509.ExtendedKeyUsage([x509.ExtendedKeyUsageOID.SERVER_AUTH]),False)
        .sign(private,hashes.SHA256()).public_bytes(serialization.Encoding.DER))
    blob=struct.pack(fmt,reserved,len(old),kl,old,key)
    upgrade(blob[:-176]+credentials()[-176:],False)
    upgrade(blob[:36]+bytes(640)+key,False)
    updated=upgrade(upgrade(blob,True),False)
    r,n,k,cert,secret=struct.unpack(fmt,updated)
    assert (r,k,secret)==(reserved,kl,key)
    leaf=x509.load_der_x509_certificate(cert[:n])
    leaf.verify_directly_issued_by(leaf)
    assert leaf.public_key()==x.public_key() and leaf.serial_number!=x.serial_number
    assert (leaf.not_valid_before_utc,leaf.not_valid_after_utc)==(x.not_valid_before_utc,x.not_valid_after_utc)
    ext=leaf.extensions.get_extension_for_class
    assert set(ext(x509.SubjectAlternativeName).value)=={addr,x509.DNSName("igate.local")}
    assert not ext(x509.BasicConstraints).value.ca
    assert ext(x509.KeyUsage).value.digital_signature and not ext(x509.KeyUsage).value.key_cert_sign
    assert list(ext(x509.ExtendedKeyUsage).value)==[x509.ExtendedKeyUsageOID.SERVER_AUTH]
    print("PASS: IPv4 migration, DNS, self-signature, key and validity retention, repeated OTA, invalid credentials")
