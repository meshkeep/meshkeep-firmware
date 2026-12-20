# Compatibility test

Gates every firmware release ([ADR 0007](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/adr/0007-firmware-fork-policy.md), [UPSTREAM.md](UPSTREAM.md) step 5, [RELEASE.md](RELEASE.md)). It shows that our depot build puts nothing different on air from a stock repeater, and that stock nodes carry and accept what it sends. The scenario is `mkhost bench compat` in [meshkeep-core](https://github.com/meshkeep/meshkeep-core) (`crates/meshkeep-host/src/bench/compat.rs`), run on the bench in [bench.md](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/bench.md). The companion build has its own run with `--under-test companion` below (meshkeep-spec#74, S20).

The release workflow reads the `PASS` lines in the two record tables below. A tag passes a record when it is one of those commits or differs from one only in Markdown files or workflow files. Write a SHA only in a record table.

## Nodes

| Role in the bench file | Board | Firmware | Host |
|---|---|---|---|
| `companion` (observer) | Wio Tracker L1 #1 | stock companion, meshcore-dev `a2921870`, `meshkeep/bench/build-stock-companion.sh` | radio1 |
| `repeater` (baseline) | Wio Tracker L1 #2 | stock repeater, meshcore-dev `a2921870`, bench settings, repeat on | radio2 |
| `depot` (under test) | Heltec V3 | our depot image for this commit, `mk_depot_Heltec_v3_bench` | radio1 |

One stock repeater, not two. Every node is on 869.462 MHz, 62.5 kHz, SF 8, CR 4/8, -9 dBm. The companion's rx log is the evidence: it hears everything the other two send. The repeater and the depot are driven and read over their serial CLI.

The bench image repeats, like a real depot, so its relay and trace checks run. Its radio settings and advert location policy (none, as in the stock repeater bench build, so both adverts have the same flags) are forced to the bench settings at boot and `set repeat`, `set tx` and `tempradio` are refused.

## Setup

1. Flash the depot image and the stock companion as in bench.md. The stock repeater is built like the companion (`-D LORA_FREQ=869.462 -D LORA_BW=62.5 -D LORA_SF=8 -D LORA_CR=8 -D LORA_TX_POWER=-9 -D ENABLE_ADVERT_ON_BOOT=0`), with `set repeat on` on first boot.
2. Provision the depot with an invite: `mkhost invite create ...`, then `mkhost depot add --port <depot port> --invite-file invite.txt`. Keep the invite file; the run needs it to seal the record that makes the depot announce.
3. The run goes from radio1, which holds the companion and the depot. The stock repeater is on radio2 and is reached through a line bridge, since the harness takes a serial path or `host:port` for each node. On radio2, bound to loopback, one client, no `fork`:

   ```
   socat TCP-LISTEN:7002,bind=127.0.0.1,reuseaddr /dev/serial/by-id/usb-Seeed_Studio_Seeed_Wio_Tracker_L1_95DD5F2947A8BD78-if00,raw,echo=0
   ```

   On radio1, forward it: `ssh -N -L 7002:127.0.0.1:7002 pi@radio2`. Use only that one port on radio2; it also carries other kit. Stop the bridge and the tunnel after the run.
4. Bench file on radio1, `compat.toml`:

   ```toml
   [[node]]
   name = "wio1"
   port = "/dev/serial/by-id/usb-Seeed_Studio_Seeed_Wio_Tracker_L1_96C541B5A173E1AE-if00"
   role = "companion"

   [[node]]
   name = "wio2"
   port = "127.0.0.1:7002"
   role = "repeater"

   [[node]]
   name = "heltec"
   port = "/dev/serial/by-path/platform-fd500000.pcie-pci-0000:01:00.0-usb-0:1.2:1.0-port0"
   role = "depot"
   ```

## Run

Dry run first: it opens nothing and prints the nodes, the settings the guard needs and the plan.

```
mkhost bench compat --bench compat.toml --invite-file invite.txt
mkhost bench compat --bench compat.toml --invite-file invite.txt --transmit --out bench-runs
```

Opening the depot's port resets a Heltec V3; the run waits 3 s for its boot output. Evidence goes to `bench-runs/compat-<unix time>/`: `notes.txt` (one line per step, every CLI reply, every packet the companion heard with its hex), `frames.txt` (every companion frame), `summary.txt` (each node's settings, firmware, key and verdict). The run takes about 6 minutes.

## What passes

The guard first: every node reports the bench settings (`get radio`, `get tx` on the repeaters, the companion's self info) or nothing transmits. A node that moves off them is refused again before each transmit. The harness sends only `advert` and `advert.zerohop` over a CLI and never `set`, `tempradio` or `reboot`.

| Step | Passes when |
|---|---|
| Stock repeater flood advert heard | the companion hears the baseline advert |
| Depot flood advert matches stock | header, path (none), flags, location block and name form equal; key, timestamp, signature and name may differ |
| Stock repeater relays the depot advert | the companion hears the same payload with one hash added, the stock repeater's |
| Companion accepts the depot advert | the companion pushes an advert for the depot's key (it checks the signature) |
| Zero-hop adverts match stock | as for the flood advert, direct route |
| Repeaters list each other as neighbours | `neighbors` on each shows the other's key |
| Stock repeater relays the companion's advert and channel text | one hop, its own hash |
| Depot relay equals stock relay | same route, type and payload, same path but for the last hash |
| Both repeaters count the companion's packets | `stats-packets` `recv` grows on each |
| Trace through the stock repeater, and through the depot | `PUSH_CODE_TRACE_DATA` returns the hash and an SNR |
| Depot announces | after the run puts a sealed record on air (flood, path set to the stock repeater's hash), the companion hears announcements: `RAW_CUSTOM` (type 0x0F) with marker 0x6B, version 1, link kind 1, from the invite's depot ID when the invite names one |
| Stock repeater forwards a depot announcement | an announcement the depot sent along the stock repeater's hash is heard again, same payload, with the hash used up |

The run passes when no step fails. Steps not run are listed on the last line of `notes.txt`; a release run should have none.

## Not covered

- Advert signatures are not verified by the host (no Ed25519 there). The companion accepting the advert stands for it.
- `get radio` and `get tx` report stored settings, not what the radio runs after a `tempradio`. Bench images refuse `tempradio`.
- The check is on the companion's rx log, so packets over 173 bytes are not seen.
- Packets of the depot's own protocol other than announcements (replays, requests) are the bench tests' business, not this one's.

## Companion under test

`mkhost bench compat --under-test companion` puts our companion build in the stock companion's place, checks that a stock handshake and contact sync see no Meshkeep frame (`0x50` or `0xD0`), byte-compares ordinary advert, channel message, direct message and trace traffic both ways with a stock companion observer (key, timestamp, signature and name allowed where boards differ), and checks that a Meshkeep flood from our companion is relayed by the stock repeater. Layouts C and D of the [bench plan](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/plans/companion-firmware.md#4-bench-plan):

| Layout | Role in the bench file | Board | Firmware | Host |
|---|---|---|---|---|
| C | `mkcompanion` (under test) | Heltec V3 | our companion image for this commit, `mk_companion_Heltec_v3_usb_bench` | radio1 |
| C | `companion` (observer) | Wio Tracker L1 #1 | stock companion, meshcore-dev `a2921870`, bench settings | radio1 |
| C | `repeater` | Wio Tracker L1 #2 | stock repeater, meshcore-dev `a2921870`, bench settings, repeat on | radio2 |
| D | `mkcompanion` (under test) | Wio Tracker L1 #1 | our companion image for this commit, `mk_companion_WioTrackerL1_usb_bench` | radio1 |
| D | `companion` (observer) | Heltec V3 | stock companion, meshcore-dev `a2921870`, `meshkeep/bench/build-stock-companion.sh Heltec_v3_companion_radio_usb` | radio1 |
| D | `repeater` | Wio Tracker L1 #2 | stock repeater, meshcore-dev `a2921870`, bench settings, repeat on | radio2 |

The same bench file shape as above names the three roles. Run `mkhost bench compat --under-test companion --bench <file> --invite-file <file>` dry first, then with `--transmit`.

## Record

One line per run on a release candidate. A run passes only with the verdict `PASS` on the commit shown; the SHA is the firmware commit the depot image was built from.

| Tested commit | Date | meshkeep-core commit | Stock | Result | Evidence |
|---|---|---|---|---|---|
| f4f6e4f4721c0c2958236ccccd4e4248f063dc88 | 2026-12-18 | `bd59c4f` | stock `a2921870` | PASS | [2026-12-18-compat/run2](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-18-compat/run2) |
| 542d3f26b1a79212d2a460cbbc33daa3e88fdc82 | 2026-12-19 | `35f1c17` | stock `a2921870` | PASS | [2026-12-19-depot-542d3f26](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-19-depot-542d3f26) |
| f34c39345f8499d13d3ff798841124e398356315 | 2026-12-20 | `6ee625d` | stock `a2921870` | PASS | [2026-12-20-release-gate-f34c3934](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-20-release-gate-f34c3934) |
| d48743921d41c279bfaa67fd4a1e2ca9033515cc | 2026-12-20 | `8b9bb6c` | stock `a2921870` | PASS | [2026-12-20-release-gate-d4874392](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-20-release-gate-d4874392) |

## Companion record

One line per companion run on layouts C and D. Only a `PASS` line releases companion images for the commit shown, or for a later commit that differs from it only in Markdown and workflow files.

| Tested commit | Date | meshkeep-core commit | Stock | Result | Evidence |
|---|---|---|---|---|---|
| 542d3f26b1a79212d2a460cbbc33daa3e88fdc82 | 2026-12-19 | `35f1c17` | stock `a2921870` | PASS | [2026-12-19-s20-compat](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-19-s20-compat) |
| f34c39345f8499d13d3ff798841124e398356315 | 2026-12-20 | `6ee625d` | stock `a2921870` | PASS | [2026-12-20-release-gate-f34c3934](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-20-release-gate-f34c3934) |
| d48743921d41c279bfaa67fd4a1e2ca9033515cc | 2026-12-20 | `8b9bb6c` | stock `a2921870` | PASS | [2026-12-20-release-gate-d4874392](https://github.com/meshkeep/meshkeep-spec/tree/main/docs/bench-results/2026-12-20-release-gate-d4874392) |
