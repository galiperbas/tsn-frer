#!/usr/bin/env python3
"""Analysis of an avionics run: healthy latency, outage after the failure, unaffected flows, state after recovery.

Usage: python3 analyze_avionics.py <run.vec> <failure_time_s> [<deploy_time_s>]
"""
import re, sys, collections, statistics
vecf = sys.argv[1]; T_FAULT = float(sys.argv[2]); T_DEPLOY = float(sys.argv[3]) if len(sys.argv) > 3 else None
ini = open("streams.ini").read()
port2stream = {int(p): n for n, p in re.findall(r'name: "([^"]+)"[^}]*?udp\.destPort == (\d+)', ini)}
period = {n: int(p) * 1e-9 for n, p in re.findall(r'name: "([^"]+)"[^}]*?packetInterval: (\d+)ns', ini)}
deadline = {n: int(p) * 1e-9 for n, p in re.findall(r'name: "([^"]+)"[^}]*?maxLatency: (\d+)ns', ini)}
paths = {n: [x.strip().strip('"') for x in p.split(',')] for n, p in re.findall(r'name: "([^"]+)"[^}]*?pathFragments: \[\[([^\]]*)\]\]', ini)}
sink2port = {f"{node}.app[{i}].sink": int(p) for node, i, p in re.findall(r'\*\.(\w+)\.app\[(\d+)\]\.io\.localPort = (\d+)', ini)}
vec, data, tend = {}, collections.defaultdict(list), 0
for line in open(vecf):
    if line.startswith("vector "):
        p = line.split()
        if p[3].startswith("packetLifeTime"):
            m = p[2].split(".", 1)[1]
            if m in sink2port: vec[p[1]] = port2stream[sink2port[m]]
    elif line[:1].isdigit():
        p = line.split()
        if p[0] in vec:
            t, d = float(p[2]), float(p[3]); data[vec[p[0]]].append((t, d)); tend = max(tend, t)
uses = lambda s: any({a, b} == {"SW1", "SW2"} for a, b in zip(paths[s], paths[s][1:]))
healthy = [d for s in data for t, d in data[s] if t < T_FAULT]
print(f"[healthy] end-to-end latency: mean {statistics.mean(healthy)*1e6:.1f} us, median {statistics.median(healthy)*1e6:.1f} us, max {max(healthy)*1e6:.1f} us; "
      f"deadline misses: {sum(1 for s in data for t, d in data[s] if t < T_FAULT and d > deadline[s] + 1e-12)}")
aff = [s for s in paths if uses(s)]; un = [s for s in paths if not uses(s)]
print(f"flows using the failed link: {len(aff)}, not using it: {len(un)}")
def gaps(s, t0, t1):
    pts = [t for t, d in data[s] if t0 <= t <= t1]
    return [(b - a, a, b) for a, b in zip(pts, pts[1:])]
if T_DEPLOY:
    outs = []
    for s in aff:
        after = [t for t, d in data[s] if t > T_FAULT]
        before = [t for t, d in data[s] if t <= T_FAULT]
        outs.append(((after[0] if after else tend) - (before[-1] if before else T_FAULT), s, bool(after)))
    rec = [o for o in outs if o[2] and o[1] != "VIDEO"]  # the video is reported separately (protected by FRER)
    print(f"[affected, {len(rec)} flows excluding video] outage: mean {statistics.mean(o[0] for o in rec)*1e3:.1f} ms, min {min(o[0] for o in rec)*1e3:.1f}, max {max(o[0] for o in rec)*1e3:.1f} ms; not recovered: {sum(1 for o in outs if not o[2])}")
    bad_un = [s for s in un if any(g > 1.5 * period[s] for g, a, b in gaps(s, 0, tend))]
    print(f"[unaffected] flows with an outage: {len(bad_un)}")
    post = T_DEPLOY + 0.01
    late = sum(1 for s in data for t, d in data[s] if t > post and d > deadline[s] + 1e-12)
    n_post = sum(1 for s in data for t, d in data[s] if t > post)
    exp = sum((tend - post) / period[s] for s in paths)
    print(f"[after recovery > {post:.3f} s] delivered {n_post} / expected ~{exp:.0f}; deadline misses {late}")
    v = [o for o in outs if o[1] == "VIDEO"]
    if v: print(f"[VIDEO] outage {v[0][0]*1e3:.1f} ms")
    vd = [d for t, d in data["VIDEO"] if t > post]
    if vd: print(f"[VIDEO] latency after recovery: mean {statistics.mean(vd)*1e6:.1f} us")
# --- jitter and packet loss ratio (PLR) ---
def jit(xs):  # latency variation: standard deviation and (max - min)
    return statistics.pstdev(xs) * 1e6, (max(xs) - min(xs)) * 1e6
vh = [d for t, d in data["VIDEO"] if t < T_FAULT]
if vh:
    print(f"[VIDEO] healthy latency: mean {statistics.mean(vh)*1e6:.1f} us")
    sd, pp = jit(vh)
    print(f"[VIDEO] healthy jitter: std {sd:.2f} us, max-min {pp:.2f} us")
if T_DEPLOY:
    vpost = [d for t, d in data["VIDEO"] if t > T_DEPLOY + 0.01]
    if vpost:
        sd, pp = jit(vpost)
        print(f"[VIDEO] jitter after recovery: std {sd:.2f} us, max-min {pp:.2f} us")
first = min(t for t, d in data["VIDEO"])
v_exp = round((tend - first) / period["VIDEO"]) + 1
v_rx = len(data["VIDEO"])
print(f"[VIDEO] PLR (whole run): {max(0, v_exp - v_rx)} / {v_exp} packets = {100 * max(0, v_exp - v_rx) / v_exp:.2f} %")
