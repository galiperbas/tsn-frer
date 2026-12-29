"""Compare receiver arrivals in the published figure or two OMNeT++ ETV vectors."""
import argparse
from pathlib import Path
from xml.etree import ElementTree


def figure_times(path):
    # Figure 2 uses x=120..840 for 0..500 ms. Skip the origin of each curve.
    root = ElementTree.parse(path).getroot()
    curves = root.findall(".//{http://www.w3.org/2000/svg}polyline")
    if len(curves) != 2:
        raise ValueError("Expected the two curves in the supplied Figure 2")
    return [[(float(pair.split(",")[0]) - 120) / 1.44
             for pair in curve.attrib["points"].split()[1:]] for curve in curves]


def vector_times(path):
    arrivals = []
    vector_id = None
    with path.open(encoding="utf-8") as source:
        for line in source:
            fields = line.split()
            if not fields:
                continue
            if (fields[0] == "vector" and len(fields) >= 5
                    and fields[2].endswith(".monitor.app[0].sink")
                    and fields[3].strip('"').split(":")[0] == "packetLifeTime"):
                if vector_id is not None or fields[4] != "ETV":
                    raise ValueError(f"{path}: expected one ETV video sink vector")
                vector_id = fields[1]
            elif fields[0] == vector_id:
                arrivals.append(1000 * float(fields[2]))
    return arrivals


def summarize(times, sent):
    if len(times) < 2 or len(times) > sent:
        raise ValueError("Check the video sink vector and the transmitted count")
    gaps = [b - a for a, b in zip(times, times[1:])]
    if min(gaps) < 0:
        raise ValueError("Out-of-order timestamps")
    return len(times), sent - len(times), max(gaps)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vec", nargs=2, type=Path, metavar=("REACTIVE", "FRER"))
    parser.add_argument("--sent", type=int, default=1250,
                        help="Video packets sent per completed run (default 1250)")
    args = parser.parse_args()
    if args.vec:
        print("Source: monitor packetLifeTime timestamps (ms)")
        series = [vector_times(p) for p in args.vec]
    else:
        if args.sent != 1250:
            parser.error("Use --sent only with --vec")
        print("Source: Figure 2 coordinates (approximate times, not raw traces)")
        series = figure_times(Path(__file__).with_name("video-arrivals.svg"))
    results = [summarize(times, args.sent) for times in series]
    for name, (received, missing, gap) in zip(("Reactive", "FrerReactive"), results):
        print(f"{name:12} received={received:4}  missing={missing:3}  "
              f"loss={100*missing/args.sent:5.2f}%  max gap={gap:.1f} ms")
    if not args.vec:
        if [(n, round(g, 1)) for n, _, g in results] != [(812, 175.6), (1250, 0.4)]:
            raise SystemExit("Figure and reference results disagree")


if __name__ == "__main__":
    main()
