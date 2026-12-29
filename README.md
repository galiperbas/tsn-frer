# Link failure in an avionics TSN: FRER vs. reactive rescheduling

**OMNeT++ 6.4 · INET 4.7 · C++ · IEEE 802.1Qbv / 802.1CB / 802.1Qcc**

A video stream crosses a real avionics Time-Sensitive Network, and one link fails.
This project compares two ways to recover from the failure:

- **FRER (802.1CB):** the video is sent over two link-disjoint paths from the start.
- **Reactive CNC:** after the failure, a central controller computes new routes and new Qbv gate schedules.

The controller's computation time is **measured, not assumed**. The simulation deploys the new schedule only after the computation has really finished.

![Side-by-side receiver video at the moment of the link failure](docs/media/frer_comparison.gif)

*Left: no FRER, so the picture is lost for the duration of the CNC computation. Right: with FRER, the second copy keeps arriving. [Full video](docs/media/frer_comparison.mp4)*

## Results

The link SW2–SW1 fails at t = 0.1 s. It carries the video and 51 other flows.

| | Reactive CNC (no FRER) | FRER |
|---|---|---|
| Video outage | **175.6 ms** | **none** |
| Video packets lost | 438 of 1250 (35 %) | 0 |
| CNC computation time (wall-clock) | 170.3 ms | 179.4 ms |
| Other 51 affected flows, mean outage | 175.9 ms | 182.3 ms |
| 190 unaffected flows | no outage | no outage |
| Flows rejected / deadline misses after recovery | 0 / 0 | 0 / 0 |
| Cost | none | +25.1 Mbps on each of the 2 backup links (0.40 % of total traffic) |

- **The outage is the computation time.** Over four runs, outage minus computation was 0.4–5.3 ms, which is the wait for the next 6.4 ms gate cycle boundary.
- **Qbv scheduling dominates the computation** (104–127 ms of ~170–220 ms). Over 30 repetitions the computation took 173.5 ms at minimum, 199.1 ms median and 359.3 ms at maximum.
- **The effect on picture quality was measured on a real H.264 video.** When the 175.6 ms loss hits a key frame (GOP 2 s), 41 frames are corrupted and the picture is disturbed for about 1.7 s. With intra-only coding, only 3 frames are corrupted.
- **Healthy network:** mean end-to-end latency 26.1 µs, maximum 59.9 µs. The video has a constant 40.6 µs latency (zero jitter, no-wait Qbv windows).

<p align="center">
  <img src="docs/figures/topology.png" width="48%" alt="Network topology with the two video paths">
  <img src="docs/figures/outage_vs_computation.png" width="48%" alt="Outage vs measured CNC computation time">
</p>
<p align="center">
  <img src="docs/figures/computation_phases.png" width="48%" alt="CNC computation time by phase">
  <img src="docs/figures/video_psnr.png" width="48%" alt="Per-frame PSNR of the received video">
</p>

## What was built

**`ReactiveGateScheduleConfigurator`**: a CNC model for runtime TSN reconfiguration, derived from INET's `EagerGateScheduleConfigurator`.

- **Trigger:** a parameter change at the moment of the failure (from `ScenarioManager`).
- **Recompute:** finds the single-path flows that used the failed link and computes shortest paths on the remaining topology. The Qbv placement for these flows is redone with a **zero-wait** check over the whole gate cycle; a flow that cannot be placed without waiting is rejected. Flows that did not use the link keep their windows, so they see no disturbance.
- **Measured computation time:** wall-clock time is measured with `std::chrono` for each phase (topology, routing, Qbv scheduling).
- **Deployment:** after that much simulated time, at the next gate cycle boundary. Forwarding tables and GCLs are updated, talkers are re-phased, and stale queued frames are dropped.
- **FRER flows** are left untouched; the surviving copy keeps arriving.

**Problems found in INET 4.7.0 and fixed in the subclass:**

- **Overlaps across the cycle boundary.** The overlap check compared absolute times, so windows that wrap around the cycle could collide. It is now cyclic (modulo the gate cycle).
- **Results differed between Windows and Linux.** Flows were sorted by priority only, with an unstable sort. Sorting by priority, then period, then name makes the result platform-independent.
- **FRER shared link reserved twice.** The link the two FRER paths share was reserved once per path, which shifted the second path by one frame time. A single window is now used on the shared hop.
- **Routes overwritten by learning.** New forwarding entries could be overwritten by MAC learning; they are now written as manual entries.
- **Gate cycle restarted at runtime.** A GCL change made `PeriodicGate` restart its cycle; deployment is now aligned to the global cycle.

**Tooling:**

- **`convert.py`:** turns the ECRTS 2025 data set into INET network and stream configuration files.
- **`analyze_avionics.py`:** reports latency, outage, jitter and loss from the result files.
- **`video/`:** EvalVid-style trace-driven video evaluation and the comparison video.

## Network and scenarios

The network is the **ECRTS 2025 Industrial Challenge** data set (Thales): 5 switches, 15 end stations, 8 switch-to-switch links at 1 Gbps, and 241 periodic streams with periods of 200 µs–6.4 ms.

A camera (on SW2) to monitor (on SW4) video stream was added: 1264 B frames every 400 µs, about 25 Mbps.

- Primary path P1: camera–SW2–SW1–SW4–monitor
- FRER path P2: camera–SW2–SW3–SW4–monitor

All streams are scheduled with Qbv on a 6.4 ms gate cycle.

| Config | Description |
|---|---|
| `Healthy` | No failure; reference latency and deadlines |
| `Reactive` | SW2–SW1 fails at 0.1 s; the CNC computes and deploys new routes and GCLs |
| `FrerReactive` | Same failure; the video uses FRER, the other affected flows are handled reactively |
| `ReconfigNoFault` | Validation: redeploying a schedule without a failure must not disturb any traffic |
| `Timing` | The computation is repeated 30 times to report its distribution |

## Running it

Requirements:

- OMNeT++ 6.x (tested with 6.4.0)
- INET 4.7.0
- Python 3

On Windows, use the OMNeT++ Shell (`mingwenv.cmd`).

```bash
# 1. Copy the files into an INET 4.7.0 tree and rebuild INET
cp -r tsn-frer-reactive-rescheduling/inet/* /path/to/inet-4.7.0/
cd /path/to/inet-4.7.0 && . setenv && make -j4 MODE=release

# 2. Get the data set and generate the stream configuration
cd showcases/tsn/framereplication/avionics
curl -L -o TSN_Streams.txt https://github.com/ecrtsorg/challenge2025-tsn/raw/HEAD/TSN_Streams.txt
python3 convert.py

# 3. Run: in the GUI (choose a config), or on the command line
inet -u Qtenv
inet -u Cmdenv -c Reactive          # about 3 min for 0.5 s of simulated time
inet -u Cmdenv -c FrerReactive

# 4. Analyse a run
python3 analyze_avionics.py "results/Reactive-#0.vec" 0.1 \
    $(grep deployTime "results/Reactive-#0.sca" | awk '{print $4}')
```

The CNC prints its work to the console:

- computation time per phase
- number of rerouted and rejected flows
- deployment time

The computation time depends on the machine, so expected values vary by a few milliseconds from run to run.

**Video evaluation** (optional) needs ffmpeg with libx264. Use the 640×360 Big Buck Bunny clip, starting at 38 s:

```bash
cd video
python3 trace_video.py big_buck_bunny.mp4 38 175.6   # applies the measured 175.6 ms outage
```

## Repository layout

```
inet/                                  files to copy into an INET 4.7.0 tree
  src/inet/linklayer/configurator/gatescheduling/common/
    ReactiveGateScheduleConfigurator.{ned,h,cc}    the CNC module
  showcases/tsn/framereplication/avionics/
    AvionicsNetwork.ned                network (generated by convert.py)
    omnetpp.ini                        scenarios
    convert.py                         data set -> INET configuration
    analyze_avionics.py                result analysis
video/                                 trace-driven video evaluation
docs/
  report_tr.pdf                        project report (IEEE format, Turkish)
  figures/  media/
```

## Assumptions and limitations

- **Optimistic for the reactive approach.** Failure detection and the transfer of GCLs to the switches take zero time. With IEEE 802.1ag CFM, detection would add about 11.7 ms; the `failureDetectionTime` parameter exists to try this.
- **Desktop machine.** The computation time was measured on a desktop PC; an embedded CNC would likely be slower.
- **Greedy scheduling.** Flows are placed one by one, which does not guarantee an optimal schedule. All flows could be placed for this failure.
- **One failure scenario.** Only one link failure was studied, and it is one that FRER can protect. A failure on the hops shared by both paths (camera–SW2, SW4–monitor) would defeat FRER. FRER is applied to the video only.
- **Short simulation.** 0.5 s of simulated time covers about 34 gate cycles after recovery. Time synchronisation is ideal (no gPTP).

## Background

- IEEE 802.1CB-2017, Frame Replication and Elimination for Reliability.
- IEEE 802.1Qbv-2015, Enhancements for Scheduled Traffic.
- IEEE 802.1Qcc-2018, Stream Reservation Protocol enhancements (centralized configuration).
- M. Boyer, R. Henia, "Embedded reconfiguration of TSN", ECRTS 2025 Industrial Challenge.
- Á. Gracia et al., "Embedded reconfiguration of TSN: Dual reconfiguration with dropping and reclaiming", LITES 11(1), 2026.
- F. Dürr, N. G. Nayak, "No-wait packet scheduling for IEEE time-sensitive networks (TSN)", RTNS 2016.
- J. Klaue, B. Rathke, A. Wolisz, "EvalVid – A framework for video transmission and quality evaluation", 2003.

## About

This was a graduate term project in real-time communications (December 2026). The full write-up is in [`docs/report_tr.pdf`](docs/report_tr.pdf) (Turkish).

**Contributions:**

- **Mine:** problem definition, scenario design and the main design decisions:
  - Qbv in both scenarios
  - measured instead of assumed delays
  - no SAT/ILP solver
  - a published data set
  - a single-failure scope

  I also ran the simulations and checked the results.
- **Claude (Anthropic), an AI coding assistant:** wrote the code under my direction.

**Licenses:**

- **Code:** LGPL-3.0-or-later, as a derivative of INET (see `LICENSE`).
- **Data set:** not included; it is downloaded from its source.
- **Video:** "Big Buck Bunny" © 2008 Blender Foundation, CC BY 3.0.

### Türkçe özet

Gerçek bir aviyonik TSN ağında (ECRTS 2025 veri seti) bir hat koptuğunda video akışının nasıl etkilendiği OMNeT++/INET ile incelendi. İki çözüm karşılaştırıldı:

- **FRER (yedek yol):** Video hiç kesilmedi. Bedeli, yedek yolun iki hattında 25 Mbps ek trafik.
- **Reaktif CNC:** Kesinti, CNC'nin ölçülen hesaplama süresi kadar (yaklaşık 175 ms) sürdü. Bu kesinti, gerçek bir videoda 1,7 saniyeye kadar görüntü bozulmasına yol açtı.
