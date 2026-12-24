# AIOCgate · APRS iGate for ESP32-S3 and AIOC

Turn a handheld FM radio into a standalone **1200-baud APRS iGate**. AIOCgate decodes AX.25 packets on an ESP32-S3, forwards eligible traffic to APRS-IS over Wi-Fi and shows what your antenna hears. After setup you can unplug the computer and close the browser.

[First installation](docs/install.md) · [Operator guide](docs/operate.md) · [Firmware and tests](docs/technical.md) · [Mobile view](docs/assets/mobile.png)

![AIOCgate dashboard showing six hours of APRS traffic, USB audio level, Wi-Fi signal and recently heard stations](docs/assets/overview.png)

*Example traffic from the offline browser test. The on-air frequency shown by the panel is a fixed beacon label.*

## What you need

| Part | What to check |
| --- | --- |
| ESP32-S3 | 16 MB flash, a COM port and a native USB host port with 5 V VBUS. The reference board uses GPIO48 for its RGB LED. |
| [AIOC USB radio interface](https://github.com/skuep/AIOC) | USB ID `1209:7388`, USB Audio Class 2 and HID push-to-talk. Use a data cable. |
| Analog FM radio and antenna | The Baofeng DM-1701 in analog mode is the reference setup. Check audio wiring and PTT compatibility on other radios. |
| Network and power | Trusted 2.4 GHz WPA2/WPA3 Wi-Fi and one stable 5 V supply through COM. Use a computer for the first installation. |

```text
FM radio ── audio + PTT ── AIOC ── USB OTG ── ESP32-S3 ── Wi-Fi ── APRS-IS
                                                │             └── LAN dashboard
                                         COM / 5 V power
```

## First packet

1. **Start on receive.** Leave the radio unplugged while you [build and install](docs/install.md#first-installation) the signed firmware. Connect the AIOC to the native USB port. Keep COM connected to the computer.
2. **Join Wi-Fi.** Run `python configure.py` and choose **1** for local monitoring. On a trusted home or shack network, run it again and choose **18** to enable the local HTTP dashboard.
3. **Open [http://igate.local/](http://igate.local/)** on your phone or computer. No app or certificate is needed. If the name does not resolve, use `http://` and the IP shown by `python configure.py --status`. [Connection help and optional HTTPS](docs/install.md#opening-the-dashboard)
4. **Listen.** Connect the radio for analog FM reception with VOX off. Use the local APRS channel. The supplied beacon text assumes **144.800 MHz**. Check **AIOC online**, the audio meter and **Recently heard**. The board cannot read or set your radio frequency.
5. **Start gating.** In **Settings**, enter your authorized callsign and a unique SSID. Select **Save and restart**. The board calculates the APRS-IS passcode. Look for **APRS-IS verified**, then check **Packet log** for an `RF>IS` event marked **Sent**.

A verified login confirms a connection. A public map pin requires a position report. To publish one, enter both coordinates in **Settings**. Leaving them blank keeps position reporting off.

> **Use a trusted LAN.** The panel has no password. Anyone on the same subnet who can reach the panel can change the profile, enable transmission or submit a signed update. HTTP traffic is unencrypted. Use USB or optional HTTPS for Wi-Fi credentials. Never forward the dashboard or KISS ports to the internet. APRS packets, positions, messages and telemetry can be public.

## Choose your operating mode

| Goal | Where to go |
| --- | --- |
| See RF coverage | **Heard stations** shows direct and repeated paths. [Station map](docs/assets/map.png) works offline with fresh fixes. Street tiles are opt-in. |
| Gate internet messages to local stations | Review [TX setup](docs/operate.md#before-enabling-tx), then choose **Supervised TX** or **Enable TX** for automatic resume. |
| Exchange messages | **Messages** supports APRS-IS and direct RF, replies, acknowledgements and cancellation. |
| Add local services | **Settings** offers a WIDE1-1 or callsign fill-in digipeater, KISS TCP, RF position beacons and APRS-IS telemetry. |
| Troubleshoot or update | **Radio & TX** has calibration and a direct RF test. **System** has counters, restart and [signed OTA](docs/install.md#wi-fi-updates). |

Radio transmission and optional services start **off** on a fresh installation. Verify your operating privileges, station setup and local channel plan before enabling RF. AIOCgate uses one half-duplex modem and requires verified APRS-IS for normal transmit operation.

## Project

Created by [Silviu · YO6SAY](https://www.qrz.com/db/YO6SAY). [Buy me a coffee](https://buymeacoffee.com/silviu)

Original code is available under the [MIT License](LICENSE) from AIOCgate contributors. See [third-party credits and licenses](docs/technical.md#credits-and-licenses) for the USB driver, Leaflet and ESP-IDF components.
