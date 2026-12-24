"""USB console for AIOCgate. Never pass credentials as command-line options."""
import getpass
import os
import re
import struct
import sys
import time
import zlib

import serial
from serial.tools import list_ports


def connect():
    port=os.getenv("AIOCGATE_PORT")
    ports=[port] if port else [p.device for p in list_ports.comports() if (p.vid,p.pid)==(0x1a86,0x55d3)]
    if len(ports)!=1:
        raise RuntimeError("Connect one board through COM (1a86:55d3) or select its port with AIOCGATE_PORT.")
    # Toggling DTR and RTS separately resets this board while checking status.
    return serial.Serial(ports[0],115200,timeout=.25,write_timeout=2,exclusive=True if os.name=="posix" else None)


def request(s, data, prefix, seconds):
    s.reset_input_buffer()
    s.write(b"\n"+data+b"\n")
    s.flush()
    until=time.monotonic()+seconds
    while time.monotonic()<until:
        line=s.readline()
        if line.startswith(prefix):
            return line.strip().decode("ascii",errors="replace")
        if data==b"IG?" and not line:
            s.write(b"IG?\n")
    raise RuntimeError("No response. Check COM and close other serial monitors.")


def status(s,verbose=True):
    report=request(s,b"IG?",b"IGATE v=1 ",5)
    d=dict(p.split("=",1) for p in report.split()[1:] if "=" in p)
    if verbose: print(report,flush=True)
    return d


def encode(ssid,password,call=""):
    name=ssid.encode()
    key=password.encode()
    keep_wifi=not name and not key and bool(call)
    if not keep_wifi and (not 1<=len(name)<=32 or not 8<=len(key)<=63 or b"\0" in name+key):
        raise ValueError("Use a 1–32 byte SSID and an 8–63 byte WPA2/WPA3 password.")
    if call:
        if not re.fullmatch(r"[A-Z0-9]{1,6}(?:-(?:[1-9]|1[0-5]))?",call):
            raise ValueError("Check your callsign and APRS SSID.")
        base=call.split("-")[0]
        if not any(c.isdigit() for c in base) or not any(c.isalpha() for c in base):
            raise ValueError("Enter your own amateur radio callsign.")
    raw=struct.pack("33s64s10s6x",name,key,call.encode())
    return b"IG SET "+(raw+struct.pack("<I",zlib.crc32(raw))).hex().encode()


def beacon_command(call,lat,lon):
    if not re.fullmatch(r"[A-Z0-9]{1,6}(?:-(?:[1-9]|1[0-5]))?",call):
        raise ValueError("Invalid callsign.")
    if (not re.fullmatch(r"[0-9]{2}[0-5][0-9]\.[0-9]{2}[NS]",lat)
            or not re.fullmatch(r"[0-9]{3}[0-5][0-9]\.[0-9]{2}[EW]",lon)
            or float(lat[:-1])>9000 or float(lon[:-1])>18000):
        raise ValueError("Invalid APRS coordinates. Use degrees and decimal minutes.")
    spec=f"{call} {lat} {lon}".encode("ascii")
    return f"IG POS {zlib.crc32(spec):08x} ".encode("ascii")+spec


def web_credentials(ip):
    from datetime import datetime, timedelta, timezone
    import hashlib
    import ipaddress
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    address=ipaddress.IPv4Address(ip)
    if address.is_unspecified or address.is_multicast:
        raise ValueError("Wait for a valid Wi-Fi address.")
    private=ec.generate_private_key(ec.SECP256R1())
    name=x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME,"AIOCgate")])
    now=datetime.now(timezone.utc)
    certificate=(x509.CertificateBuilder().issuer_name(name).subject_name(name)
        .public_key(private.public_key()).serial_number(x509.random_serial_number())
        .not_valid_before(now-timedelta(days=1)).not_valid_after(now+timedelta(days=365))
        .add_extension(x509.SubjectAlternativeName([x509.IPAddress(address), x509.DNSName("igate.local")]),critical=False)
        .add_extension(x509.BasicConstraints(ca=False,path_length=None),critical=True)
        .add_extension(x509.ExtendedKeyUsage([x509.ExtendedKeyUsageOID.SERVER_AUTH]),critical=False)
        .sign(private,hashes.SHA256()))
    cert=certificate.public_bytes(serialization.Encoding.DER)
    key=private.private_bytes(serialization.Encoding.DER,serialization.PrivateFormat.TraditionalOpenSSL,
                              serialization.NoEncryption())
    if not (len(cert)<=640 and len(key)<=176):
        raise ValueError("HTTPS credentials exceed the device limits.")
    raw=struct.pack("<32xHH640s176s",len(cert),len(key),cert,key)
    command=f"IG WEB {zlib.crc32(raw):08x} ".encode()+raw.hex().encode()
    return command,hashlib.sha256(cert).hexdigest()


def heard(s):
    s.reset_input_buffer()
    s.write(b"\nIG HEARD\n")
    until=time.monotonic()+6
    count=0
    while time.monotonic()<until:
        line=s.readline().strip()
        if line==b"IG END":
            if not count: print("No stations heard yet.")
            return
        if line.startswith(b"HEARD "):
            print(line.decode("ascii","replace"))
            count+=1
    raise RuntimeError("Incomplete station list.")


def tx_command(s,command):
    if request(s,b"IG TX "+command,b"IG ",5)!="IG OK":
        raise RuntimeError("Command rejected. Check TX mode, calibration, AIOC and APRS-IS.")


def stop(s):
    tx_command(s,b"OFF")
    for _ in range(10):
        d=status(s,False)
        if d["ptt"]=="0" and d["txmode"]=="0" and d.get("tx_saved","0")==d.get("tx_save_error","0")=="0":
            print("Receive only. PTT released and automatic TX resume disabled.")
            return
        time.sleep(.2)
    raise RuntimeError("Cannot confirm PTT release. Switch off the radio.")


def monitor_tx(s,current,choice):
    if current.get("ptt")!="0" or current.get("txmode")!="0" or current.get("tx_saved","0")!="0":
        raise RuntimeError("Stop TX first.")
    if choice=="10":
        print("100 AIOC PTT cycles. Physically unplug both jacks from the radio.")
        if input("Both jacks disconnected? Type UNPLUGGED > ")!="UNPLUGGED": return
        run_bench(s)
        return
    print("Check simplex FM, VOX off, low power, TX timeout and calibrated audio levels.")
    load=choice=="11"
    if load:
        print("One test frame into a 50 ohm VHF dummy load rated for your radio output.")
        if input("Confirm the load and supervised transmission. Type LOAD > ")!="LOAD": return
    else:
        print("Two-way mode can transmit eligible messages on the tuned frequency.")
        if input("Confirm operating privileges, calibration and supervision. Type SEND > ")!="SEND": return
    print("Press Ctrl+C to stop TX. If COM control fails, switch off the radio.")
    try:
        tx_command(s,b"LOAD 50OHM SUPERVISED" if load else b"LIVE SUPERVISED DIRECT")
        start=time.monotonic()
        while True:
            time.sleep(1)
            d=status(s)
            if d["txmode"]=="0":
                if d["tx_err"]!=current["tx_err"]: raise RuntimeError("TX failed.")
                if load and int(d["bench_ok"])!=int(current["bench_ok"])+1:
                    raise RuntimeError("No playback confirmation.")
                return
            tx_command(s,b"PING")
            if load and time.monotonic()-start>35:
                raise RuntimeError("Channel unavailable.")
    finally:
        stop(s)


def run_bench(s):
    first=status(s)
    if not all(first.get(k)==v for k,v in dict(rx="1",hid="1",ptt="0",txmode="0",bench="0").items()):
        raise SystemExit("USB or HID check failed. PTT was not activated.")
    start=int(first["bench_ok"])
    until=time.monotonic()+240
    try:
        if request(s,b"IG TX BENCH AIOC-UNPLUGGED-FROM-RADIO",b"IG ",5)!="IG OK":
            raise RuntimeError("Command rejected.")
        last=start
        while time.monotonic()<until:
            time.sleep(3)
            d=status(s)
            if (d["tx_err"]!=first["tx_err"] or d["errors"]!=first["errors"] or
                    d["hid"]!="1" or int(d["ms"])<int(first["ms"]) or int(d["bench_ok"])<last):
                raise RuntimeError("Stream error, PTT fault or unexpected restart.")
            last=int(d["bench_ok"])
            if d["txmode"]=="0":
                if last!=start+100 or d["ptt"]!="0" or d["bench"]!="0":
                    raise RuntimeError("Bench test ended early.")
                time.sleep(2)
                end=status(s)
                if (end["rx"]!="1" or end["ptt"]!="0" or end["txmode"]!="0" or
                        int(end["audio_ms"])<=int(d["audio_ms"]) or end["errors"]!=first["errors"]):
                    raise RuntimeError("Cannot confirm audio resumed.")
                print("PASS 100 RX/TX/RX, PTT off, audio advanced",flush=True)
                break
        else:
            raise TimeoutError("Bench test timed out.")
    finally:
        if request(s,b"IG TX OFF",b"IG ",5)!="IG OK":
            raise RuntimeError("Cannot confirm stop. Keep the radio disconnected.")


def main():
    with connect() as s:
        if sys.argv[1:]==["--status"]:
            status(s)
            return
        if sys.argv[1:]==["--heard"]: return heard(s)
        if sys.argv[1:]==["--stop"]: return stop(s)
        if not sys.stdin.isatty() or len(sys.argv)!=1:
            raise RuntimeError("Open an interactive terminal or use --status, --heard or --stop.")
        print("AIOCgate  /  ESP32-S3  /  Check TX mode before connecting a radio")
        current=status(s)
        print("""
 1   Connect Wi-Fi only
 2   Connect Wi-Fi and publish to APRS-IS
 3   Clear configuration and return to local RX
 4   Change callsign and keep Wi-Fi
 5   Monitor audio, connections and counters
 6   Publish position and status
 7   Disable position and status
 8   View heard stations
 9   Adjust audio until restart
10   Test USB with both radio jacks disconnected
11   Send one frame into a dummy load
12   Enable supervised two-way operation, direct path
13   Stop TX and clear automatic resume
14   Publish telemetry to APRS-IS
15   Disable telemetry
16   Enable HTTPS and generate a new certificate (optional)
17   Disable the dashboard and erase its certificate
18   Enable the local dashboard over HTTP (trusted LAN only)
Enter  Exit without changes""")
        choice=input("Select 1–18 > ").strip()
        if choice=="8": return heard(s)
        if choice=="13": return stop(s)
        if choice=="9":
            print("Use a steady idle RMS reading at squelch 0. Keep the volume fixed after calibration.")
            values=[int(input(label+" > ")) for label in (
                "PCM amplitude 100–24000","Preamble 60–700 ms","Tail 10–200 ms","Idle RMS 1–4000")]
            tx_command(s,("SET "+" ".join(map(str,values))).encode())
            print("Applied until reboot. TX remains off.")
            return
        if choice in ("10","11","12"):
            return monitor_tx(s,current,choice)
        if choice in ("14","15","16","17","18"):
            if choice=="14":
                print("Chip temperature, Wi-Fi RSSI and counters will be public on APRS-IS.")
                if input("Publish telemetry? Type YES > ")!="YES": return
                data=b"IG TLM ON"
            elif choice=="15": data=b"IG TLM OFF"
            elif choice in ("16","18"):
                if current.get("wifi")!="1" or current.get("ip","-")=="-":
                    raise RuntimeError("Connect to Wi-Fi first.")
                if not sys.stdout.isatty(): raise RuntimeError("Use a local terminal.")
                print("Anyone on this subnet can control TX and upload signed updates. Never forward the port.")
                if choice=="18":
                    print("HTTP is unencrypted. This replaces any HTTPS certificate. Change Wi-Fi over COM or HTTPS.")
                    if input("Enable HTTP on a trusted LAN? Type YES > ")!="YES": return
                    data=b"IG WEB HTTP"
                else:
                    if input("Generate a new HTTPS certificate? Type YES > ")!="YES": return
                    data,fingerprint=web_credentials(current["ip"])
            else: data=b"IG WEB OFF"
            if request(s,data,b"IG ",5)!="IG SAVED": raise RuntimeError("Command rejected.")
            if choice=="16":
                print("Certificate SHA-256",fingerprint)
            print("Saved. Checking restart…")
            field,want={"14":("telemetry","1"),"15":("telemetry","0"),
                        "16":("web","1"),"17":("web","0"),"18":("web","1")}[choice]
            for _ in range(24):
                time.sleep(2)
                d=status(s,False)
                if choice in ("16","18") and (d.get("http")=="1")!=(choice=="18"): continue
                if d.get(field)==want and (choice not in ("16","17","18") or d["wifi"]=="1"):
                    print("Setting confirmed.")
                    if choice=="18":
                        print(f"Open http://igate.local/ or http://{d['ip']}/ on your LAN.")
                    if choice=="16":
                        print(f"Password-free panel at https://igate.local/ or https://{d['ip']}/. Verify the fingerprint.")
                        if d["ip"]!=current["ip"]: print("IP address changed. Use igate.local or renew the certificate for IP access.")
                    return
            raise RuntimeError("Restart unconfirmed. Check --status.")
        if choice=="5":
            print("Ctrl+C closes the monitor. The iGate stays running.")
            try:
                while True:
                    d=status(s)
                    print(f"Audio USB {d['rx']}  •  Wi-Fi {d['wifi']}  •  APRS-IS {d['is']}"
                          f"  •  Valid frames {d['good']}  •  Forwarded {d['sent']}"
                          f"  •  Positions {d.get('positions','-')}  •  Status {d.get('reports','-')}")
                    if "rms" in d:
                        print(f"RMS {d['rms']} • peak {d['peak']} • clipping {int(d['clip_ppm'])/10000:.3f}%"
                              f" • USB {d['errors']} errors • FCS {d['bad']} • PTT {d['ptt']} • {d['decision']}")
                    time.sleep(2)
            except KeyboardInterrupt:
                return
        if choice not in ("1","2","3","4","6","7"):
            return
        if choice in ("6","7"):
            if "beacon" not in current or current["mode"]!="gate":
                raise ValueError("Configure an iGate callsign first.")
            if choice=="7":
                data=b"IG POS OFF"
            else:
                lat=input("Latitude DDMM.mmN or DDMM.mmS > ").strip().upper()
                lon=input("Longitude DDDMM.mmE or DDDMM.mmW > ").strip().upper()
                data=beacon_command(current["call"],lat,lon)
                print(f"{current['call']} • {lat} {lon} • 144.800 MHz FM")
                print("Position and status will be public on APRS-IS at startup and every 30 minutes.")
                if input("Publish? Type YES > ")!="YES": return
        elif choice=="3":
            if input("Clear iGate configuration and return to local RX? Type YES > ")!="YES": return
            data=b"IG LOCAL"
        else:
            print("Credentials are stored unencrypted on the board. The console omits them from logs.")
            if choice=="4":
                if current["mode"]=="local" or "call" not in current:
                    raise ValueError("Configure Wi-Fi with option 2 first.")
                ssid=password=""
            else:
                ssid=input("2.4 GHz Wi-Fi network name > ")
                password=getpass.getpass("Wi-Fi password (hidden) > ")
                if not ssid or not password: raise ValueError("Network name and password required.")
            call=""
            if choice in ("2","4"):
                print("Received packets and your iGate callsign will be public."
                      "\nAPRS-IS uses cleartext TCP on port 14580.")
                call=input("Your callsign with a unique SSID, e.g. N0XYZ-10 > ").strip().upper()
                if not call: raise ValueError("Callsign required.")
                print("AIOCgate calculates the APRS-IS passcode automatically.")
                if input("Publish received packets to APRS-IS? Type YES > ")!="YES": return
            data=encode(ssid,password,call)
        if request(s,data,b"IG ",5)!="IG SAVED":
            raise RuntimeError("Configuration rejected.")
        print("Settings saved. Restarting…")
        time.sleep(2)
        for _ in range(24):
            d=status(s)
            if choice=="3" and d["mode"]=="local":
                print("Local mode enabled.")
                return
            if choice=="7" and d.get("beacon")=="0":
                print("Position and status reports disabled.")
                return
            if choice=="6" and d["is"]=="verified":
                if d.get("positions")=="0" or d.get("reports")=="0":
                    time.sleep(2)
                    continue
                print("Position and status sent to APRS-IS.")
                return
            if d["wifi"]=="1" and (choice=="1" or d["is"]=="verified"):
                print("Wi-Fi connected." if choice=="1" else "APRS-IS verified. Publishing enabled.")
                if d["rx"]!="1": print("Check the AIOC connection on the USB port.")
                return
            if d["is"]=="rejected":
                raise RuntimeError("APRS-IS rejected the login. Check your callsign and server.")
            if d["is"]=="unexpected":
                raise RuntimeError("Unexpected server reply. Publishing is blocked.")
            time.sleep(2)
        print("Still waiting. The board retries automatically. Use --status to check.")


if __name__=="__main__":
    try:
        main()
    except (ValueError,RuntimeError,serial.SerialException,EOFError,KeyboardInterrupt) as e:
        print("Setup stopped.",str(e),file=sys.stderr)
        sys.exit(1)
