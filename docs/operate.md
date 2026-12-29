# Operating AIOCgate

[Overview](../README.md) · [Installation](install.md) · [Modem and routing](technical.md)

## Read the dashboard

The header follows you through all eight views. On a phone, use the menu at the top left. The callsign is the configured station identity. **APRS-IS verified** means the server accepted the login. **Autonomous TX** means the gateway is armed. **PTT active** means the firmware is keying the radio.

| View | What to look for |
| --- | --- |
| Overview | Select 1, 6 or 24 hours. Counts cover the selected history with a partial final five-minute interval. Hover, touch or focus the graph and use the arrow keys to inspect an interval. |
| Heard stations | Search by callsign. Direct, via digi and internet sightings have separate ages. The Local column describes routing eligibility. |
| Station map | View decoded positions less than 30 minutes old. Pick a marker or callsign. **Fit all** resumes automatic framing after panning. A saved iGate position enables distance calculations. |
| Messages | Compose, reply or cancel retries. The message count includes received and sent records. |
| Packet log | Search the last 16 routing events. An RF reception can have a separate forwarding result. |
| Radio & TX | Check audio, calibrate RX, supervise TX or send a single test packet. |
| Settings | Edit your callsign, servers, position and services. Wi-Fi fields appear only on HTTPS. Leave them blank to keep the network. |
| System | Check totals since boot, USB recovery, APRS-IS sessions, service status, memory and firmware. Restart or update from here. |

![AIOCgate offline Leaflet map with a selected station and distance rings](assets/map.png)

The local grid and station list use data from the board. Turning on **Street map** requests tiles for the visible area from [OpenStreetMap](https://www.openstreetmap.org/copyright). Without internet access, the station markers and scale still work. A missing fix or base position gives an unknown distance, shown as a dash.

## Receive and forward

Use analog simplex FM, disable VOX and receive tone filtering, and select your local APRS frequency. This version advertises **144.800 MHz** in position packets. If your channel differs, leave position reporting off until the beacon text and panel have been adapted. AIOC carries audio and PTT. It cannot confirm the radio channel, power, timeout or antenna.

Start at moderate volume and allow eight seconds of steady background for calibration. AIOCgate can learn either a squelched or open receiver. A tight squelch can cut off the beginning of a packet.

**Input peak** and **Input clipping** show the original USB audio. **Auto RX gain** shows the gain used at the **Decoder peak** each second. Brief clicks when squelch opens can register on the input meter. Only sustained overload triggers the warning. If it appears, lower the radio volume slightly. Software cannot recover audio already clipped by the AIOC. RX gain leaves the radio volume knob and TX level unchanged.

A valid frame increments RX. For forwarding, look for **RF>IS · Sent** in the log. Two receptions of the same packet can produce two sends. APRS-IS handles duplicate detection. **Dropped RF → IS** includes offline, expired and failed sends. Prohibited paths appear under **Blocked RF → IS**. A successful socket write alone cannot confirm how another service displays a packet.

Use a DNS pool such as `rotate.aprs2.net` on port `14580` in **Settings**. New installations use that pool first and `euro.aprs2.net` as a fallback. An upgrade preserves saved server settings. The board disconnects before switching servers and discards queued traffic on disconnect.

## Before enabling TX

Verify authorization for your operating mode, antenna or suitable load, simplex frequency, VOX off, minimum suitable power and an active radio transmit timeout. Check transmit deviation and decodability independently. RX calibration measures the background and cannot calibrate TX deviation.

1. With TX off, open **Radio & TX**. Check **Noise floor** shows **auto** and the channel can clear. Use **Recalibrate RX** after changing the radio or volume. Wait for clipping warnings to clear.
2. Choose **Supervised TX** to gate eligible local traffic only while the tab is visible. Hiding the tab requests a stop. If supervision is lost, the six-second lease expires.
3. For standalone operation, choose **Enable TX** in the header and confirm. **TX pending** waits for checks. **Autonomous TX** continues with the browser closed and can resume after a power cycle. A verified APRS-IS connection, healthy AIOC audio and PTT control, a learned background and a clear channel are required.
4. Use **Stop TX** before changing cables, settings or firmware. It clears automatic resume. Verify RX only and physical PTT release. If the dashboard becomes unreachable, autonomous operation may continue. Switch off the radio if you cannot confirm it has stopped.

**Audio settings** accepts TX amplitude 100–24000 PCM, preamble 60–700 ms, tail 10–200 ms and idle RMS 1–4000. Manual levels last until restart. Enabling autonomous TX stores the callsign, amplitude, preamble and tail. The board learns RX again on startup. A manually changed noise floor requires automatic calibration before enabling autonomous TX.

### Confirm an RF transmission

With autonomous TX enabled and a clear channel, **Send RF test** requests a single direct public status packet with a unique ID. It contains no coordinates and has no digipeater path or APRS-IS copy from this node. Allow at least five minutes between tests.

**Sent to AIOC** confirms local handoff. To verify the RF path, find the same ID in a second receiver’s decoded packets or in a raw APRS-IS packet delivered by a different iGate. Check the source, path and time. A map pin can come from an internet position report and cannot prove RF coverage.

Console option 10 performs 100 PTT cycles. Physically unplug both AIOC radio jacks first. Option 11 is a separate supervised test for a properly rated 50-ohm dummy load.

## Messages and local services

- **Messages** accepts up to 67 printable ASCII characters excluding `|`, `~` and `{`. Use the complete destination callsign including SSID. Select APRS-IS or direct RF. RF requires autonomous TX. An addressed message may be acknowledged automatically. Outgoing messages request an ACK and can make up to three attempts with the panel closed. **Cancel** stops future attempts. Rejection, timeout and receipt are distinct states.
- **Position and status** use APRS degrees and decimal minutes. For example, 45°00.00′ N and 025°00.00′ E become `4500.00N` and `02500.00E`. Enter your own location only if you intend to publish it. APRS-IS position repeats every 30 minutes with a status report about 15 seconds later. Model and comment share a 21-character budget. Clear both coordinates and use RF interval 0 to disable the position.
- **RF beacon** sends the position directly. Zero disables it. Choose 10–1440 minutes and set both coordinates. The first beacon is scheduled two minutes into the verified session and waits for autonomous TX readiness.
- **Fill-in digipeater** repeats eligible direct frames addressed first to WIDE1-1, your callsign or both according to Settings. Check local coordination before enabling it.
- **KISS TCP** lets a compatible packet application use the ESP32 as a modem. Connect one LAN client to the board on TCP 8001. Start with RX only. RX and TX permits eligible frames from your configured callsign. There is no password or transport encryption on KISS.
- **Telemetry** sends device temperature, Wi-Fi signal, packet and error counts, and state flags to APRS-IS every 30 minutes. Chip temperature reflects the ESP32 die. The board has no ambient weather or USB power-bank charge reading.

## When something looks wrong

| Symptom | First check |
| --- | --- |
| No audio | Check USB host power, the data cable and AIOC identification. Review USB errors and starts in System. |
| Audio but no packets | Verify local analog APRS traffic, squelch, receive tone, jack seating, volume and FCS errors. |
| Login verified but no map pin | Enter both coordinates if public reporting is intended. Watch the position and status counters. |
| Cannot save settings | Stop TX and wait for any active firmware or profile trial to finish. |
| A profile reverts | A new profile gets up to 100 seconds to establish Wi-Fi, the dashboard and, when configured, verified APRS-IS. Check the old network and server credentials. |
| TX stays pending or suspended | Check the status under Radio & TX. Verify AIOC, APRS-IS, channel, clipping and calibration. After a fault, stop TX and check the station before rearming. |
| Check memory | Retry Stop TX. Verify local PTT and the saved state over COM. Keep the radio off if automatic resume is uncertain. |
| Page unreachable | Use the [IP fallback and fingerprint checks](install.md#opening-the-dashboard). |
