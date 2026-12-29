# Video delivery during a link failure in an avionics TSN

**OMNeT++ 6.4.0 · INET 4.7.0 · C++ · Python · IEEE 802.1CB FRER · IEEE 802.1Qbv**

Can a camera keep delivering packets while a central controller rebuilds the network schedule? In this simulation, the monitor received **1,250 of 1,250 packets with FRER** and **812 of 1,250 with reactive recovery alone**. Both runs disabled the same link at 100 ms.

[Turkish report](docs/report_tr.pdf) · [C++ controller](inet/src/inet/linklayer/configurator/gatescheduling/common/ReactiveGateScheduleConfigurator.cc) · [Scenarios](inet/showcases/tsn/framereplication/avionics/omnetpp.ini) · [Media](docs/media/) · [Check the results](#check-the-results)

![Cumulative arrivals at the monitor. After the failure at 100 ms the reactive curve stays flat for 175.6 ms. The FRER curve continues at the original rate.](video-arrivals.svg)

The flat section shows when the monitor stopped receiving packets. Once the reactive schedule took effect, packets arrived at the original rate again. The 438 missing packets were never retransmitted.

## Experiment

The [ECRTS 2025 industrial case study](https://doi.org/10.4230/LIPIcs.ECRTS.2025.22) supplies 241 periodic streams across 15 end stations and five switches. I added a camera and monitor to the simulation. The camera sends a 1,200-byte UDP payload every 400 µs (24 Mb/s of application data). All links run at 1 Gb/s.

| Video route | Path | Active before failure |
|---|---|---|
| Primary | Camera → SW2 → **SW1** → SW4 → Monitor | Both scenarios |
| Redundant | Camera → SW2 → **SW3** → SW4 → Monitor | FRER scenario only |

At 100 ms, the scenario disables SW2 → SW1. In the FRER run, SW2 sends copies over both branches from the start and SW4 removes duplicates. The camera and monitor access links are shared. A failure on either shared link would interrupt both copies.

### Results from two 0.5 s runs

| Receiver or controller metric | Reactive | FRER for video + reactive recovery for other streams |
|---|---:|---:|
| Longest interval between video arrivals | 175.6 ms | 0.4 ms (normal cadence) |
| Missing video packets | 438 (35.04%) | 0 (0%) |
| Measured controller computation | 170.3 ms | 179.4 ms |
| New schedule active at simulation time | 275.2 ms | 281.6 ms |
| Mean interruption of the other 51 affected streams | 175.9 ms | 182.3 ms |
| Rejected streams | 0 | 0 |

**The trade-off.** Protecting the camera added about 25.1 Mb/s on each of SW2 → SW3 and SW3 → SW4. Each 6.4 ms cycle carries 16 video packets, so those two links require 32 extra transmission windows in total. The other 51 affected streams still depend on controller recovery.

**Timing matters.** The 175.6 ms value spans the last arrival before failure and the first arrival afterwards. The controller finished computing at 270.3 ms and deployed at the next cycle boundary, 275.2 ms. The two measurements use different start and end events. The loss percentage depends on the observation window.

## Check the results

With Python 3, run this from the repository root without installing OMNeT++.

```bash
python3 check_video.py
```

The script counts the plotted arrivals and estimates the largest gap from the rounded coordinates of Figure 2. This checks consistency with the published chart. For an independent measurement, use the raw vectors from your own completed runs as shown below. The original raw traces are not included.

## Controller design

The [controller](inet/src/inet/linklayer/configurator/gatescheduling/common/ReactiveGateScheduleConfigurator.cc) extends INET’s `EagerGateScheduleConfigurator`. It measures topology extraction, routing and Qbv scheduling with `std::chrono`. Since event processing does not advance the simulation clock, the model explicitly adds that elapsed time before deployment.

1. When `ScenarioManager` triggers reconfiguration, exclude disabled links and identify affected single-path streams.
2. Preserve unaffected stream offsets. Find replacement routes and greedily place all instances of each rerouted stream across the cycle. Reject a rerouted stream if no zero-wait placement fits.
3. Update forwarding tables, gate control lists and source offsets on a cycle boundary. The protected video keeps its existing schedule.

The 6.4 ms cycle is the least common multiple of the stream periods. The model uses one gated FIFO per output port. All streams use gate 0 and PCP 0, so equal-priority ties are resolved by period and name. The scheduler checks conflicts across the cycle boundary and reserves a single window on the shared source hop before replication.

## Reproduce the simulation

Use a configured OMNeT++ 6.4.0 environment, a clean INET 4.7.0 source tree, Python 3 and Bash. On Windows use the OMNeT++ Shell. Start in the cloned `tsn-frer` directory. The copy step adds the project files to INET. Set `INET_ROOT` to your own absolute path.

```bash
PROJECT_ROOT="$PWD"
INET_ROOT="/path/to/inet-4.7.0"
test -f "$INET_ROOT/setenv" && cp -R "$PROJECT_ROOT/inet/." "$INET_ROOT/" &&
  cd "$INET_ROOT" && . ./setenv && make -j4 MODE=release
```

After a successful build, generate the configuration from the [Thales dataset](https://github.com/ecrtsorg/challenge2025-tsn) and run the comparison in the same shell.

```bash
cd "$INET_ROOT/showcases/tsn/framereplication/avionics"
curl -fL https://github.com/ecrtsorg/challenge2025-tsn/raw/HEAD/TSN_Streams.txt -o TSN_Streams.txt
python3 convert.py
inet -u Cmdenv -c Reactive
inet -u Cmdenv -c FrerReactive
```

Expect 242 streams including the camera. For a visual walkthrough use `inet -u Qtenv -c FrerReactive`. Other configurations are `Healthy` (no failure), `ReconfigNoFault` (redeploy without failure) and `Timing` (30 controller measurements).

```bash
python3 "$PROJECT_ROOT/check_video.py" --vec \
  "results/Reactive-#0.vec" "results/FrerReactive-#0.vec"

for config in Reactive FrerReactive; do
  base="results/$config-#0"
  deploy=$(awk '$1=="scalar" && $3=="deployTime" {print $4; exit}' "$base.sca")
  if [ -n "$deploy" ]; then
    python3 analyze_avionics.py "$base.vec" 0.1 "$deploy"
  else
    echo "Missing deployment time in $base.sca"
  fi
done
```

The quick check assumes one completed 0.5 s run per vector and 1,250 packets sent. For a different known count, pass `--sent N`. The [full analysis](inet/showcases/tsn/framereplication/avionics/analyze_avionics.py) also covers latency, jitter and deadline checks. Compare the trends across machines. The reported 30-run timing experiment ranged from 173.5 to 359.3 ms (median 199.1 ms).

## How the outage affected H.264 video

A [separate experiment](video/) applied the measured 175.6 ms loss interval to an encoded 24 fps clip. OMNeT++ carried synthetic UDP traffic. Only the duration of the interruption was transferred to the clip.

With a two-second GOP, loss at a key frame affected 41 frames (about 1.7 s), including 15 frozen frames. Loss between key frames affected 18 frames (0.75 s). The experiment classified frames below 35 dB PSNR as degraded. The affected interval includes visual corruption as well as freezing.

For the video step, install NumPy and FFmpeg with libx264, then supply a local copy of the 640×360 source.

```bash
cd "$PROJECT_ROOT/video"
python3 trace_video.py /path/to/big_buck_bunny.mp4 38 175.6
```

## Scope and contributions

This graduate project models a single internal link failure with ideal clock alignment, immediate failure notification and zero control-message transfer delay. The 40.6 µs baseline video latency and zero measured jitter describe this simulated workload. The controller timings come from a desktop CPU. The greedy schedule has no optimality guarantee.

I selected the comparison, defined the failure scenario and timing assumptions, ran the simulations and reviewed the results. Claude assisted extensively with implementation, debugging, literature review, figures and drafting. ChatGPT assisted with editing and the repository documentation and check script. The [report](docs/report_tr.pdf) includes the contribution statement.

**References and licensing.** [ECRTS dataset](https://github.com/ecrtsorg/challenge2025-tsn) · [Related rescheduling study](https://doi.org/10.4230/LITES.11.1.2) · [Code license](LICENSE) (LGPL-3.0-or-later). Video source: [Big Buck Bunny](https://www.bigbuckbunny.org/), © 2008 Blender Foundation, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).

## Türkçe özet

Bu çalışmada, aviyonik bir TSN ağında hat koptuğunda kamera akışının merkezi denetleyiciyi beklemeden sürüp süremeyeceğini inceledim. Tek yollu senaryoda alıcıya 175,6 ms boyunca yeni paket ulaşmadı. FRER ile 1.250 paketin tamamı ulaştı. Bunun için ikinci yolun iki bağlantısında ayrı ayrı yaklaşık 25,1 Mb/s ek kapasite kullanıldı.

