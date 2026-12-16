from pathlib import Path
import json, math, subprocess, sys, tempfile

# ZUCK Global Airports. A bare M1 T6 starts on the opposite approach.
def check(probe, apt):
    with tempfile.TemporaryDirectory() as folder:
        output = Path(folder) / "route.json"
        def route(query):
            subprocess.run([probe, apt, "ZUCK", query, str(output)], check=True,
                           stdout=subprocess.DEVNULL)
            return json.loads(output.read_text(encoding="utf8"))["points"]

        reference = route("F M1 T6")
        # Compare the bend only, excluding the two routes' different endpoints.
        bend = [(x, y) for x, y in reference if -1281 < x < -1253 and 643 < y < 682]
        if len(bend) < 8:
            raise RuntimeError("Check ZUCK scenery version and reference turn")
        def distance(p, a, b):
            x, y = p[0]-a[0], p[1]-a[1]
            dx, dy = b[0]-a[0], b[1]-a[1]
            t = max(0, min(1, (x*dx+y*dy)/max(1e-12, dx*dx+dy*dy)))
            return math.hypot(x-t*dx, y-t*dy)
        worst = 0
        for query in ("602 M1 T6", "602 M1 T6 Z4"):
            points = route(query)
            error = max(min(distance(p, a, b) for a, b in zip(points, points[1:])) for p in bend)
            print(f"{query}: {error:.2f} m")
            worst = max(worst, error)
        if worst > 1:
            raise SystemExit("M1 right turn diverges from the painted connector")

if __name__ == "__main__":
    check(*sys.argv[1:])
