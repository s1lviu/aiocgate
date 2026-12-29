"""Run offline tests. Optional argument points to Dire Wolf's gen_packets and atest."""
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile

root=Path(__file__).resolve().parents[1]
def run(*args):
    subprocess.run(args,cwd=root,check=True)
with tempfile.TemporaryDirectory() as tmp:
    for header in ("freertos/FreeRTOS.h","freertos/queue.h","freertos/semphr.h",
                   "freertos/task.h","esp_timer.h","esp_random.h","usb/uac2_host.h"):
        h=Path(tmp)/header
        h.parent.mkdir(exist_ok=True)
        h.touch()
    # Compile the actual upload and trial code against in-memory flash and task stubs.
    admin=(root/"main/admin.c").read_text()
    (Path(tmp)/"panel_origin.h").write_text(admin[admin.index("#define PANEL_HOST"):admin.index("static bool on_lan(")])
    upload=admin[admin.index("static bool receive_body("):admin.index("static esp_err_t web_tx(")]
    (Path(tmp)/"web_tx.h").write_text(admin[admin.index("static esp_err_t web_tx("):admin.index("static esp_err_t handler(")])
    config=(root/"main/config.c").read_text()
    (Path(tmp)/"auto_tx.h").write_text(config[config.index("typedef struct { char call[10]"):config.index("static int nibble(")])
    trial=admin[admin.index("static void trial("):admin.index("void ota_diagnostics(")]
    (Path(tmp)/"ota_functions.h").write_text(upload+trial)
    (Path(tmp)/"web_features.h").write_text(admin[admin.index("static void quote_bytes("):admin.index("static bool receive_body(")])
    (Path(tmp)/"profile_trial.h").write_text(config[config.index("static bool write_profile("):config.index("static bool save_config(")])
    network=(root/"main/network.c").read_text()
    (Path(tmp)/"resolve.h").write_text(network[network.index("static int connect_is("):network.index("static temperature_sensor_handle_t")])
    (Path(tmp)/"servers.h").write_text(network[network.index("static int try_servers("):network.index("static void network(")])
    kiss=(root/"main/kiss_tcp.c").read_text()
    (Path(tmp)/"kiss_client.h").write_text(kiss[kiss.index("static void from_client("):kiss.index("static bool local_client(")]+kiss[kiss.index("static void serve_client("):kiss.index("static void kiss_task(")])
    for test,modules in (("features",["session","beacon","route","modem","kiss"]),("update",[]),("session",["session","beacon","modem"]),("route",["route"]),
                         ("link",["session","beacon","route","modem","kiss"]),("channel",[]),("exchange",["route","modem"]),("radio",["route","modem","kiss","session","beacon"])):
        exe=Path(tmp)/test
        run(os.environ.get("CC","cc"),"-std=c11","-D_DEFAULT_SOURCE","-I","main","-I",tmp,"-Wall","-Wextra","-Werror",
            "-fsanitize=address,undefined","main/gate.c",*[f"main/{m}.c" for m in modules],
            f"tests/test_{test}.c","-lm","-o",exe)
        if test=="features":
            for line in subprocess.check_output([exe],text=True).splitlines():
                if line.startswith("PASS:"):
                    print(line)
                    continue
                tag,body=line.split(" ",1)
                obj=json.loads(body)
                if tag=="PROFILE": assert "psk" not in obj and "pass" not in obj
                if tag=="ACTIVITY": assert obj["mail"][0]["state"]==2 and obj["log"][0]["reason"]=="invalid"
                if tag=="DAY": assert obj["traffic"]==[[0,0,0]]*288 and len(obj["log"])==16
        else:
            run(exe)
for test in ["configure","afsk"]:
    run(sys.executable,"-B",f"tests/test_{test}.py")
if len(sys.argv)>1:
    run(sys.executable,"-B","tests/interop.py",*[Path(p).resolve() for p in sys.argv[1:]])
