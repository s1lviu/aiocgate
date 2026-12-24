# Installation and Wi-Fi updates

[Overview](../README.md) · [Operating the radio](operate.md) · [Technical notes](technical.md)

## First installation

Use a **16 MB ESP32-S3** with a separate USB-to-UART bridge. Keep the radio disconnected during installation and recovery. You need one data cable for the computer and another for the AIOC.

### 1. Check the two ports

- **COM or UART** connects the computer for flashing, serial setup and power. Once configured, use a single stable 5 V USB supply on COM.
- **USB or OTG** connects the AIOC. The ESP32-S3 must act as host and supply 5 V on VBUS. A charge-only cable cannot carry USB audio.
- On the reference YD-ESP32-S3, USB power routing depends on the board revision and USB-OTG jumper. Compare the [V1.4 schematic](https://github.com/vcc-gnd/YD-ESP32-S3/blob/main/5-public-YD-ESP32-S3-Hardware%20info/YD-ESP32-S3-SCH-V1.4.pdf) with your exact board before making changes. Never join GPIO pins. With host power connected, reserve that USB port for the AIOC. Avoid simultaneous power sources and backfeeding a computer.

If the board repeatedly disconnects or gets hot, disconnect power and check the wiring before continuing.

### 2. Build the signed firmware

Install [ESP-IDF 5.5.2 for ESP32-S3](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/get-started/index.html) with the Xtensa compiler. Open its activated terminal in the project root. The first build fetches Espressif’s mDNS component. The following commands build locally without writing to the board.

```sh
python tools/build.py --new-key
```

Run `--new-key` **once per signing identity**. The build refuses to replace an existing key. Back up `keys/ota-signing.pem` outside the repository, keep it private and retain it across upgrades. The installed app accepts an update only when its signature matches the installed signing identity. A fresh key cannot update another installation over Wi-Fi.

| Output | Use |
| --- | --- |
| `dist/aioc-igate-s3-16mb.bin` | Full first-install image at address `0x0`. Overwrites the settings area. |
| `dist/aioc-igate-ota.bin` | Signed application for **System → Firmware update**. |
| `dist/install/` | Bootloader, partition table, initial OTA selection and the verification public key. |
| `dist/SHA256SUMS` | SHA-256 checksums. The build runs `python tests/release.py` before reporting success. |

### 3. Flash over COM

Identify the correct serial port, for example `/dev/cu.usbmodem…` on macOS, `/dev/ttyACM0` on Linux or `COM5` on Windows. Close any serial monitor. Replace `PORT` below with your actual device.

```sh
python -m serial.tools.list_ports -v
python -m esptool --chip esp32s3 --port PORT flash_id
```

Confirm the chip and flash size before continuing. **The following command replaces existing firmware and clears the configuration covered by the image.** For a working AIOCgate with compatible OTA, use [Wi-Fi updates](#wi-fi-updates) instead.

```sh
python -m esptool --chip esp32s3 --port PORT write_flash 0x0 dist/aioc-igate-s3-16mb.bin
```

Keep power stable until verification completes. Let the board restart. Connect the AIOC to USB with the radio jacks still free.

### 4. Set up the board

Use the active ESP-IDF Python environment. For a separate Python 3 environment, install `python -m pip install -r requirements.txt`. Run `python configure.py` for each menu choice. On macOS, `Configure.command` also looks for `.venv/bin/python` in this folder.

Auto-detection expects one COM bridge with USB ID `1a86:55d3`. For a different bridge, set `AIOCGATE_PORT` in the same terminal, for example `export AIOCGATE_PORT=/dev/ttyUSB0` in a POSIX shell or `$env:AIOCGATE_PORT="COM5"` in PowerShell.

| Choice | Effect |
| --- | --- |
| **1** | Join 2.4 GHz Wi-Fi without a callsign or APRS-IS publishing. Use this on a fresh board. |
| **2 / 4** | Set Wi-Fi and callsign, or update the callsign only. Confirming enables APRS-IS publishing. |
| **3** | Clear the stored configuration, including web credentials, and return to local receive. |
| **5 / 8** | Watch live counters or list heard stations. |
| **6 / 7** | Enable or disable public APRS-IS position and status. Disabling position also clears periodic RF position. |
| **9** | Set session audio levels. |
| **10 / 11 / 12** | Bench PTT, a test into a dummy load, or supervised two-way operation. Read [TX setup](operate.md#before-enabling-tx) first. |
| **13** | Stop TX and clear automatic resume. |
| **14 / 15** | Enable or disable public telemetry. |
| **16** | Enable HTTPS and generate a new certificate for the dashboard. |
| **17** | Disable the dashboard and remove its stored web configuration. |
| **18** | Enable the local dashboard over HTTP on a trusted network. Replaces any HTTPS certificate. |

The serial shortcuts are `python configure.py --status`, `--heard` and `--stop`. Stop TX before editing settings. Changing the callsign through the console resets the position and optional services. A new Wi-Fi SSID through the console clears the web configuration. Choose a dashboard mode again on the new network.

## Opening the dashboard

The dashboard starts **off**. Once Wi-Fi is connected, run `python configure.py` again. Choose one mode. Updates preserve the selected mode.

| Mode | Setup | Open on the same LAN |
| --- | --- | --- |
| Local HTTP | Choose **18** and confirm on a trusted network. No certificate is required. | [http://igate.local/](http://igate.local/) |
| Optional HTTPS | Choose **16** and save the SHA-256 fingerprint printed by the console. | [https://igate.local/](https://igate.local/) |

**Who can operate the radio?** Both modes are password-free. Any client with access on the local subnet can request transmission, edit settings and upload signed firmware. Use a private, trusted network. Never forward ports 80, 443 or 8001. HTTP is unencrypted and a browser may label it “Not secure”. Change Wi-Fi credentials through USB or verified HTTPS only.

**If the name does not work**, type the full URL including the selected protocol. Replace `igate.local` with the IPv4 address shown by `python configure.py --status`. The board advertises its selected service through [mDNS](https://docs.espressif.com/projects/esp-protocols/mdns/docs/latest/en/index.html). Guest network isolation, blocked multicast and duplicate names can interfere with discovery. Reserve a stable address in DHCP when using the IP.

**HTTPS only.** Check the self-signed certificate against the saved fingerprint before trusting it on a client. Stop if it differs. A changed IP can invalidate the numeric URL while the hostname remains valid. Repeating option 16 creates a new key and certificate.

## Wi-Fi updates

**Upgrading an IP-only certificate?** Connect by the original IP. Before uploading, save the verified certificate and its public key. Starting with beta.16, the board adds `igate.local` during the OTA trial and keeps the original IP, key and expiration. The certificate fingerprint changes once. Compare the new server certificate with the saved public key, check its self-signature and both names, then trust the new fingerprint and reload the dashboard within 90 seconds. If identity checks fail, disconnect and let the trial time out. Certificates with both names remain unchanged.

1. Keep the original key in `keys/ota-signing.pem` and build a **newer** release with `python tools/build.py`. If you maintain a fork, increment `PROJECT_VER` in [CMakeLists.txt](../CMakeLists.txt) and use a clean build directory after changing the version.
2. Use **Stop TX**. Check **RX only** and that PTT has released. This clears saved TX. Keep the AIOC connected to USB, keep power on and leave the dashboard open.
3. In **System → Firmware update**, select only `dist/aioc-igate-ota.bin`. Choose **Verify and install**. The board checks signature, project name, file size and version before switching slots.
4. During the 90-second trial the device requires at least 12 seconds of USB audio without audio errors, Wi-Fi, a successful dashboard status read when the panel is enabled and verified APRS-IS if configured. A failed trial requests rollback. Confirm the new version and **OTA updates · Available** in System. Refresh the browser to load the new interface.
5. Review the settings and radio before choosing **Enable TX** again.

A single-slot installation or a lost signing key requires recovery through COM. Use the first-install procedure if you accept losing settings. Store the private key separately from any firmware you share. See [ESP-IDF OTA rollback](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/api-reference/system/ota.html) for the bootloader mechanism.
