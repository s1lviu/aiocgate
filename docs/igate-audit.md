# AIOCgate 2.0.0-beta.19 iGate audit

This review compares [beta.18](https://github.com/s1lviu/aiocgate/tree/v2.0.0-beta.18) with all eight topics in [Hessu's iGate implementation notes](https://github.com/hessu/aprsc/blob/main/doc/IGATE-HINTS.md). Routing decisions also follow the [APRS-IS design](https://www.aprs-is.net/IGating.aspx), [gating criteria](https://www.aprs-is.net/IGateDetails.aspx) and [q constructs](https://www.aprs-is.net/q.aspx).

| Topic | Finding in beta.18 | Behavior and evidence in beta.19 |
| --- | --- | --- |
| Packet content | An internal CR or LF caused rejection of the whole frame. The digipeater lost trailing line delimiters. | The uplink sends the first line with exactly one CRLF terminator. Digipeating retains the full AX.25 information field. [Audio tests](../tests/test_afsk.py) cover CR, LF and an extra packet after a line break. [Digipeater tests](../tests/test_features.c) compare the decoded bytes. |
| Embedded NUL | Both directions rejected packets containing NUL. The socket writer and AFSK encoder used string lengths. | Explicit byte counts now travel through framing, queues, TCP writes, transmit history and modulation. [Socket tests](../tests/test_link.c) compare bytes and cover the 256-byte AX.25 information limit. [Exchange tests](../tests/test_exchange.c) feed a line one byte at a time and decode the resulting audio. |
| Character encoding | High bytes generally survived, but control-byte filtering rejected some payloads. Text logging could stop at NUL. | Payloads stay binary. Only the dashboard escapes nonprintable bytes for display. Tests include Mic-E, invalid UTF-8, NUL, spaces and bytes after NUL. A text mailbox cannot acknowledge a truncated message. |
| RF loops | The third-party wrapper and limits were present. Mixed-case path markers could evade filtering. Some Internet sightings were missed, including a rejected TCPXX/qAX packet. | [Route tests](../tests/test_route.c) cover prohibited paths, local recipients, sender sightings, Internet SSIDs, associated positions and limits. [Radio tests](../tests/test_radio.c) exercise eligibility changes just before PTT. The exchange test feeds the transmitted wrapper back through the decoder and checks that it cannot return to APRS-IS. |
| Uplink duplicates | A 16-entry cache suppressed receptions for 30 seconds, including copies over different paths. | The cache is gone. Two identical receptions reach the verified socket. TX retains its own repeat protection and rate limits. The legacy status fields `dup` and `duplicates` report zero. |
| DNS names | Hostnames and regional pools already worked. | Fresh profiles use `rotate.aprs2.net` and fall back to `euro.aprs2.net`. Existing profiles retain their settings. [Profile tests](../tests/test_features.c) cover both cases. |
| DNS refresh | The application called `getaddrinfo` each time, but lwIP could reuse a cached response. | [The build](../CMakeLists.txt) caps DNS TTL at zero for lwIP. [Release checks](../tests/release.py) inspect the compiler command for the resolver. A mock resolver returns four different addresses on successive primary and fallback attempts. Upstream resolvers can still return the same address. |
| Connections and replay | Failover was sequential and the queue was cleared on disconnect. An item racing the reset had no session identifier. | Only one APRS-IS connection is active. The RF queue checks the session at reception and before sending. Private socket tests cover offline traffic, stale sessions, queued frames at EOF, a split line across reconnects and the idle timeout. |

## What goes on the air

Only a message for a station heard directly within 30 minutes and its next eligible sender position may cross from APRS-IS to RF. A recent RF sighting of the sender, an online recipient, incomplete history or a disallowed path blocks the transmission. The board rechecks these conditions before PTT. The third-party header carries `TCPIP` and the iGate callsign marked with an asterisk. The original APRS-IS path is discarded. Local beacons, mailbox replies, KISS and digipeating have separate eligibility rules.

The shared transmitter permits three starts per minute and eight per five minutes. Jobs expire after 30 seconds. The digipeater compares the source, destination and full information field for 30 seconds. The short repeat guard on other TX traffic is five seconds. On the uplink, packets expire after five seconds and never wait for the next connection.

## Verification scope

The socket test also checks the RF formatter with NUL, CR and LF at every possible byte offset for every information length from 1 to 256. All 98,688 cases check the resulting length. Nonempty lines must match byte for byte, and a leading line break must produce no uplink packet.

The [offline suite](technical.md#reproduce-the-checks) uses Clang with address and undefined-behavior sanitizers, synthetic PCM, private sockets and simulated clocks. The Dire Wolf comparison decoded 20 of 20 reference frames and 23 of 23 encoder frames. One of the latter contained an Internet wrapper and was correctly blocked from the uplink. The signed ESP32-S3 build passed image, partition, signature and corruption checks.

Live APRS-IS routing, resolver traffic on a board, OTA boot, transmitter deviation and over-the-air performance still need hardware verification. The local mailbox remains text-only. Unsupported positions, malformed headers, generic queries and overlength frames stay ineligible for automatic Internet-to-RF transmission.
