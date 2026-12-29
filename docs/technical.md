# Firmware and verification

[Overview](../README.md) · [Build and install](install.md) · [Operator guide](operate.md)

## Data path

The ESP32-S3 is the USB host, AFSK modem, packet router and HTTPS server. The browser polls the board for status, profile and activity. RF decoding, APRS-IS sessions, timers, message retries and autonomous TX run on the board.

| Layer | Implementation |
| --- | --- |
| USB | [main.c](../main/main.c) and [radio.c](../main/radio.c) use 48 kHz mono PCM16, UAC2 input interface 2 on `0x81` and output interface 1 on `0x02` with feedback on `0x82`. HID controls PTT. RX and TX alternate. |
| Modem | [afsk.h](../main/afsk.h) and [modem.c](../main/modem.c) handle Bell 202 tones at 1200 and 2200 Hz, 40 samples per bit, NRZI, HDLC bit stuffing, AX.25 UI frames with PID `0xF0` and FCS. |
| Uplink | [gate.c](../main/gate.c), [network.c](../main/network.c) and [uplink.c](../main/uplink.c) filter frames, connect to primary and fallback servers and reject replay after disconnect. |
| Downlink | [route.c](../main/route.c) and [gateway.c](../main/gateway.c) check recipients, paths, duplicates and transmit limits before keying the radio. |
| Services | [station.c](../main/station.c), [beacon.c](../main/beacon.c) and [kiss.c](../main/kiss.c) implement messages, telemetry, position reports, fill-in repeating and KISS. |
| Local control | [admin.c](../main/admin.c) serves the [dashboard](../main/index.html), announces HTTPS with mDNS and handles signed OTA. [config.c](../main/config.c) manages NVS and serial setup. |

On connection, AIOCgate requests 1× RX gain before the stream starts. It clears only a recognized boost in the AIOC's volatile AUDIO_RX register and never saves it to flash. Software gain still runs if that register cannot be verified. For each 20 ms window, the decoder gets up to 32× gain with 6 dB headroom. The noise floor, input peaks and clip counts use the original samples. The overload warning requires at least 10 samples at the ADC limit and substantial AC in each of six consecutive windows. It clears after four seconds without another sustained overload.

## Routing decisions

- **RF to APRS-IS** uses a verified session. The firmware checks AX.25 framing and FCS, filters prohibited paths including RFONLY, NOGATE, TCPIP and TCPXX, and blocks queries and loops. It uses `qAR` for direct eligible local stations when ready to gate back to RF and `qAO` otherwise. It sends every eligible reception, leaving duplicate detection to APRS-IS. The first CR or LF ends the information sent upstream. All preceding bytes, including NUL and trailing spaces, are preserved. Uplink packets expire after five seconds and belong to one connection.
- **Server selection** uses one TCP connection at a time with TCP_NODELAY. Each attempt resolves the chosen hostname again. A zero TTL cap in lwIP disables on-device DNS result caching. The [beta.19 audit](igate-audit.md) lists the routing and reconnect tests.
- **APRS-IS to RF** accepts eligible messages for a specific callsign and SSID heard directly in the last 30 minutes. A recent internet sighting of the recipient, a recent RF sighting of the sender, missing history or a disallowed path can block delivery. After a successful message, one associated sender position may follow. Ordinary internet position traffic is not broadcast. Eligible direct iGate queries can receive a rate-limited capability response.
- **Transmit budget** is shared. Up to four jobs wait for a clear channel and expire after 30 seconds. The scheduler allows at most three starts per minute and eight per five minutes. It rechecks eligibility at transmission. A lost session clears queued traffic.
- **KISS** uses port 0 data frames without FCS on TCP port 8001. TX requires an eligible UI frame with the configured source callsign. Repeated and third-party input are rejected. The fill-in digipeater consumes only the first matching unused address of a direct frame, marks it repeated and retains the rest of the path.
- **History** holds up to 64 station records, 16 log entries, 16 message records and 288 five-minute traffic buckets in RAM. Callsign and SSID are kept together. Position decoding includes uncompressed, compressed, Mic-E and supported NMEA RMC/GGA reports. Distances use the published iGate position.
- **Messages** have up to four outstanding deliveries. The board schedules retries after 45 seconds and then another 90 seconds, matching ACK or REJ by correspondent and message ID. Reboot clears mail and history. Telemetry emits APRS definitions and 30-minute samples with counter saturation flags.

## Build and trust model

Use the [signed build](install.md#first-installation) for normal use. [partitions.csv](../partitions.csv) reserves two 2 MiB app slots. The project name stays `aioc_igate` for OTA compatibility. Accepted versions are `M.m.p` and `M.m.p-beta.n`, each numeric component up to three digits. An equal or older build is rejected.

A signed OTA update is checked against the running application. This configuration leaves hardware secure boot and flash encryption off. Anyone with physical access can read stored settings or replace the firmware through COM. The optional HTTPS certificate is independent of the OTA signing key. An explicit serial command selects HTTP on port 80. The HTTP settings endpoint rejects Wi-Fi credentials. An invalid or missing certificate never triggers a fallback to HTTP. Never publish keys, serial logs, station profiles or radio recordings. The dashboard accepts the board IPv4 address and `igate.local` on its LAN. POST requests also require a custom header and a matching Origin when supplied. LAN membership grants control. Avoid port forwarding and untrusted clients.

An optional single-slot development build omits OTA. Use a separate directory to avoid mixing configuration files.

```sh
idf.py -B build-rx -DIDF_TARGET=esp32s3 -DSDKCONFIG="$PWD/build-rx/sdkconfig" build
```

## Reproduce the checks

Use a POSIX host with Python 3, Clang and its address and undefined-behavior sanitizers. These tests use private sockets and simulated devices. The hardware-only bench program is separate and never runs in CI.

```sh
python -m pip install -r requirements.txt
CC=clang python tests/run.py
```

The optional certificate test uses the same Mbed TLS sources as the firmware, compiled for the host. Run with Python `cryptography` 42 or later, a host with `arc4random_buf` and an ESP-IDF 5.5.2 checkout.

```sh
mbed="$IDF_PATH/components/mbedtls/mbedtls"
cmake -S "$mbed" -B build-host-tls -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build build-host-tls --target mbedx509 mbedcrypto
python tests/test_panel_cert.py "$mbed" build-host-tls
```

For an independent audio check, give [Dire Wolf](https://github.com/wb2osz/direwolf)’s binary folder containing `gen_packets` and `atest` as the last argument to `tests/run.py`. In the synthetic reference run both decoders reported 20 generated frames and 23 frames from the firmware encoder. These counts describe the fixtures and do not predict RF range or on-air decode rates.

The browser test uses the embedded dashboard and local Leaflet assets. It intercepts all requests, including street tiles. It checks mobile and desktop navigation, calibration, TX state, messages, settings, map fallback, escaped packet text, failed OTA and lost connections. Run with Node.js and Playwright installed.

```sh
npm install --no-save --ignore-scripts playwright@1.62.1
npx playwright install chromium
node tests/panel.cjs
```

Set `PANEL_PREVIEW` to a local output directory for simulated screenshots. After building, `python tests/release.py` checks checksums, NVS padding, partition offsets, app version, embedded assets and signature verification, including rejection of an altered copy. The [GitHub Actions workflow](../.github/workflows/check.yml) uses a disposable key. It never publishes an image.

### On-device checks for a new build

Confirm boot, USB RX and radio status with TX off. Compare the console IP with the mDNS response. Check the hostname and IP with the selected protocol. Confirm that HTTP hides Wi-Fi fields and that HTTPS matches the saved fingerprint. Read System after a Wi-Fi reconnect. Test a signed upgrade and confirm the running version after the trial. A real AIOC, radio, LAN and independent receiver are needed to verify hardware timing, multicast discovery and RF coverage.

## Credits and licenses

- Original AIOCgate code and documentation use the [MIT License](../LICENSE). Project author [Silviu · YO6SAY](https://www.qrz.com/db/YO6SAY).
- [Avery Levitt’s ESP UAC2 host driver v0.2.0](https://github.com/Averyy/esp-uac2-host/releases/tag/v0.2.0) is vendored under its [own MIT license](../vendor/usb_host_uac2/LICENSE). The local copy adapts terminal clock selection, HID checks, feedback sizing and stream monitoring for AIOC.
- [Leaflet 1.9.4](https://leafletjs.com/) uses the [BSD 2-Clause license](../notices/Leaflet-1.9.4-LICENSE.txt). The compressed JS and CSS are checked against upstream hashes. Optional map data © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright). Respect the [tile usage policy](https://operations.osmfoundation.org/policies/tiles/).
- [ESP-IDF](https://github.com/espressif/esp-idf/tree/v5.5.2) and [Espressif mDNS](https://components.espressif.com/components/espressif/mdns/versions/1.16.1) use [Apache 2.0](../notices/ESP-IDF-Apache-2.0.txt). See [component notices](../notices/) for FreeRTOS, lwIP, mbedTLS, micro-ecc, TLSF and wpa_supplicant.
- [AIOC hardware and firmware](https://github.com/skuep/AIOC) and Dire Wolf are separate projects. AIOCgate does not flash the adapter or bundle Dire Wolf.
