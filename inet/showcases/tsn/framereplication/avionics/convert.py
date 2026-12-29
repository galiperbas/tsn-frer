#!/usr/bin/env python3
"""Converts the ECRTS 2025 Industrial Challenge data set (Thales avionics TSN) to INET.
Input : TSN_Streams.txt  (https://github.com/ecrtsorg/challenge2025-tsn)
Output: AvionicsNetwork.ned, streams.ini (video on one path), streams_frer.ini (video with FRER)
Added : a 'camera' (on SW2) -> 'monitor' (on SW4) video stream.
"""
import re, sys

txt = open("TSN_Streams.txt").read()
# INET's pattern matcher matches substrings ("ES1" also matches "ES12"), so names are zero-padded
txt = re.sub(r"\bES(\d+)\b", lambda m: f"ES{int(m.group(1)):02d}", txt)
streams = []
for block in re.split(r"\n(?=TSN_Stream )", txt):
    m = re.match(r"TSN_Stream (\S+)", block)
    if not m:
        continue
    name = m.group(1)
    get = lambda k: re.search(rf"{re.escape(name)}\.{k} = (.*)", block).group(1).strip()
    streams.append(dict(name=name, source=get("source"), period_ns=int(get("period")),
                        maxFrame=int(get("maxFrameSize")), tc=int(get("trafficClass")[2:]), path=get("path").split()))

# --- topology from stream paths ---
links, nodes = set(), set()
for s in streams:
    nodes |= set(s["path"])
    for a, b in zip(s["path"], s["path"][1:]):
        links.add(tuple(sorted((a, b))))
switches = sorted(n for n in nodes if n.startswith("SW"))
ends = sorted((n for n in nodes if n.startswith("ES")), key=lambda x: x)
links.add(("SW2", "camera")); links.add(("SW4", "monitor"))

pos = {"SW1": (500, 300), "SW2": (300, 150), "SW3": (300, 450), "SW4": (700, 450), "SW5": (700, 150)}
ned = ["package inet.showcases.tsn.framereplication.avionics;", "",
       "import inet.common.scenario.ScenarioManager;", "import inet.networks.base.TsnNetworkBase;",
       "import inet.node.ethernet.EthernetLink;", "import inet.node.tsn.TsnDevice;", "import inet.node.tsn.TsnSwitch;", "",
       "// ECRTS 2025 Industrial Challenge (Thales avionics TSN): 5 switches, 15 end stations, 1 Gbps",
       "// + camera -> monitor video stream added for this project",
       "network AvionicsNetwork extends TsnNetworkBase", "{", "    submodules:",
       '        scenarioManager: ScenarioManager { @display("p=100,500;is=s"); }']
for sw in switches:
    x, y = pos[sw]; ned.append(f'        {sw}: TsnSwitch {{ @display("p={x},{y}"); }}')
import math
for i, es in enumerate(ends):
    ned.append(f'        {es}: TsnDevice {{ @display("p={950 + 120 * (i % 3)},{80 + 60 * (i // 3)}"); }}')
ned.append('        camera: TsnDevice { @display("p=100,150;i=device/webcam"); }')
ned.append('        monitor: TsnDevice { @display("p=900,600;i=device/screen"); }')
ned += ["    connections:"]
for a, b in sorted(links):
    ned.append(f"        {a}.ethg++ <--> EthernetLink <--> {b}.ethg++;")
ned.append("}")
open("AvionicsNetwork.ned", "w").write("\n".join(ned) + "\n")

# --- traffic + CNC configuration ---
deadline = {7: 0.5, 6: 1, 5: 1, 4: 2, 3: 2, 2: 2, 1: 2, 0: 2}  # challenge deadlines as multiples of the period (TC0-1 undefined -> 2 x period)
apps, sinks, cfg = {}, {}, []
VIDEO_P1 = ["camera", "SW2", "SW1", "SW4", "monitor"]   # primary path (the SW2-SW1 link will fail)
VIDEO_P2 = ["camera", "SW2", "SW3", "SW4", "monitor"]   # second, link-disjoint FRER path
video = dict(name="VIDEO", source="camera", dest="monitor", period_ns=400000, maxFrame=1264, tc=7, path=VIDEO_P1)
LIMIT = int(sys.argv[1]) if len(sys.argv) > 1 else len(streams)
all_streams = [video] + [dict(s, dest=s["path"][-1]) for s in streams[:LIMIT]]
for k, s in enumerate(all_streams):
    port = 20000 + k
    src, dst = s["source"], s["dest"]
    ai = apps.setdefault(src, []); ai.append((s, port)); appIndex = len(ai) - 1
    sinks.setdefault(dst, []).append(port)
    s["appIndex"], s["port"] = appIndex, port
lines = []
for node, lst in apps.items():
    for i, (s, port) in enumerate(lst):
        lines += [f'*.{node}.app[{i}].typename = "UdpSourceApp"', f'*.{node}.app[{i}].io.destAddress = "{s["dest"]}"',
                  f"*.{node}.app[{i}].io.destPort = {port}", f'*.{node}.app[{i}].source.packetNameFormat = "{s["name"]}-%c"',
                  f"*.{node}.app[{i}].source.packetLength = {s['maxFrame'] - 64}B",
                  f"*.{node}.app[{i}].source.productionInterval = {s['period_ns']}ns"]
for node in sorted(set(apps) | set(sinks)):
    n_src, lst = len(apps.get(node, [])), sinks.get(node, [])
    lines.append(f"*.{node}.numApps = {n_src + len(lst)}")
    for j, port in enumerate(lst):
        lines += [f'*.{node}.app[{n_src + j}].typename = "UdpSinkApp"', f"*.{node}.app[{n_src + j}].io.localPort = {port}"]
for s in all_streams:
    ml = int(s["period_ns"] * deadline[s["tc"]])
    cfg.append(f'{{name: "{s["name"]}", application: "app[{s["appIndex"]}]", source: "{s["source"]}", destination: "{s["dest"]}", '
               f'pcp: 0, gateIndex: 0, packetFilter: expr(udp.destPort == {s["port"]}), packetLength: {s["maxFrame"]}B, '
               f'packetInterval: {s["period_ns"]}ns, maxLatency: {ml}ns, pathFragments: [[{", ".join(chr(34) + n + chr(34) for n in s["path"])}]]}}')
lines.append("*.gateScheduleConfigurator.configuration = [" + ", \\\n    ".join(cfg) + "]")
# initial stream forwarding (design paths, no replication) -> StreamRedundancyConfigurator
src = [f'{{name: "{s["name"]}", source: "{s["source"]}", destination: "{s["dest"]}", packetFilter: expr(udp.destPort == {s["port"]}), '
       f'trees: [[[{", ".join(chr(34) + n + chr(34) for n in s["path"])}]]]}}' for s in all_streams]
lines.append("*.streamRedundancyConfigurator.configuration = [" + ", \\\n    ".join(src) + "]")
open("streams.ini", "w").write("# generated by convert.py (video: single path)\n" + "\n".join(lines) + "\n")
# FRER variant: only the video is replicated over two link-disjoint paths; all other streams are unchanged
q = lambda path: "[" + ", ".join(chr(34) + n + chr(34) for n in path) + "]"
frer = "\n".join(lines)
frer = frer.replace(f'pathFragments: [{q(VIDEO_P1)}]}}', f'pathFragments: [{q(VIDEO_P1)}, {q(VIDEO_P2)}]}}', 1)
frer = frer.replace(f'trees: [[{q(VIDEO_P1)}]]}}', f'trees: [[{q(VIDEO_P1)}], [{q(VIDEO_P2)}]]}}', 1)
assert frer != "\n".join(lines)
open("streams_frer.ini", "w").write("# generated by convert.py (video: FRER, two paths)\n" + frer + "\n")
print(f"{len(switches)} switches, {len(ends)} end stations + camera/monitor, {len(links)} links, {len(all_streams)} streams")
print("max frame:", max(s["maxFrame"] for s in streams), "min:", min(s["maxFrame"] for s in streams))
