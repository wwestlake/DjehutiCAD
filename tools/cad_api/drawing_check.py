"""Live check of cad_drawing (2D drawings at 1:1) in a running DjehutiCAD.

Builds a known part in a new document: a 60 x 40 x 10 mm plate with one 8 mm through hole off centre at (15, 12).
Checks:
  1. face drawing of the top face: 60 x 40 mm, one hole, area 2400 - pi*16 mm2, the hole is a closed loop of
     circumference pi*8, and every point lies inside the outline.
  2. mirror flips the drawing left to right (same size and area).
  2b. a vertical face is drawn upright (world Z up).
  3. view drawing: front 60 x 10, top 60 x 40, right 40 x 10; hidden lines add dashed edges (the hole).
  4. SVG files: written in mm at the right size, refused without overwrite, rejected for a relative path.
  5. errors: unknown body, missing face, curved face (the hole wall), unknown view.
  6. optional --part <.djo> --feature F --face-index N: a real part's face outline is written and has holes (e.g. a wall with
     a window opening).
usage: python drawing_check.py --out <folder> [--part file.djo --feature <id or name> --face-index N]
Leaves a new, unsaved document open.
"""
import argparse, math, os, re, sys
from client import Client


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--out", required=True); ap.add_argument("--part"); ap.add_argument("--feature"); ap.add_argument("--face-index", type=int)
    a = ap.parse_args(); os.makedirs(a.out, exist_ok=True)
    c = Client(); results = []
    def call(name, args, allow=False): return c.call(name, args, allow_failure=allow)
    def record(ok, label): results.append((bool(ok), label)); print(("PASS " if ok else "FAIL ") + label, flush=True)
    def near(x, y, tol=0.05): return abs(x - y) <= tol

    call("cad_ui", {"action": "document", "operation": "new", "discard": True})
    box = call("cad_create_box", {"width": 60, "depth": 40, "height": 10})
    faces = call("cad_list_faces", {"feature": box["id"]})["faces"]
    top = max((f for f in faces if f["planar"] and f["normal"][2] > 0.99), key=lambda f: f["centre"][2])
    plate = call("cad_hole", {"action": "create", "parameters": {"target": box["id"], "face": top["name"], "u": 15, "v": 12, "diameter": 8, "throughAll": True}})["id"]
    faces = call("cad_list_faces", {"feature": plate})["faces"]
    top = max((f for f in faces if f["planar"] and f["normal"][2] > 0.99), key=lambda f: f["centre"][2])
    wall = [f for f in faces if not f["planar"]]

    d = call("cad_drawing", {"action": "face", "feature": plate, "face": top["name"]})
    loops = d["loops"]; outer = [l for l in loops if l["outer"]]; holes = [l for l in loops if not l["outer"]]
    record(near(d["widthMm"], 60) and near(d["heightMm"], 40) and d["holes"] == 1, "top face is 60 x 40 mm with one hole")
    record(near(d["areaMm2"], 2400 - math.pi * 16, 0.5), "face area is 2400 - pi*16 mm2 (%.2f)" % d["areaMm2"])
    record(len(holes) == 1 and holes[0]["closed"] and near(holes[0]["lengthMm"], math.pi * 8, 0.1), "hole is a closed loop of circumference pi*8")
    inside = all(0 - 1e-6 <= p[0] <= 60 + 1e-6 and 0 - 1e-6 <= p[1] <= 40 + 1e-6 for l in loops for p in l["points"])
    record(len(outer) == 1 and inside, "every point lies inside the 60 x 40 outline")
    hx = sum(p[0] for p in holes[0]["points"]) / len(holes[0]["points"])
    m = call("cad_drawing", {"action": "face", "feature": plate, "face": top["name"], "mirror": True})
    mh = [l for l in m["loops"] if not l["outer"]][0]; mx = sum(p[0] for p in mh["points"]) / len(mh["points"])
    record(near(m["areaMm2"], d["areaMm2"], 0.01) and near(mx, 60 - hx, 0.05), "mirror flips left to right (hole x %.2f -> %.2f)" % (hx, mx))

    side = [f for f in faces if f["planar"] and f["normal"][1] < -0.99][0]
    sd = call("cad_drawing", {"action": "face", "feature": plate, "faceIndex": side["index"]})
    record(near(sd["widthMm"], 60) and near(sd["heightMm"], 10) and near(sd["frame"]["v"][2], 1), "a vertical face reads upright: 60 wide x 10 tall, world Z up")
    v = call("cad_drawing", {"action": "view", "feature": plate, "views": ["front", "top", "right"]})
    sz = {x["view"]: (x["widthMm"], x["heightMm"]) for x in v["views"]}
    record(near(sz["front"][0], 60) and near(sz["front"][1], 10) and near(sz["top"][0], 60) and near(sz["top"][1], 40)
           and near(sz["right"][0], 40) and near(sz["right"][1], 10), "front 60x10, top 60x40, right 40x10 (%s)" % sz)
    vh = call("cad_drawing", {"action": "view", "feature": plate, "view": "front", "hidden": True})
    record(vh["views"][0]["edges"] > v["views"][0]["edges"], "hidden lines add the hole's dashed edges (%d > %d)" % (vh["views"][0]["edges"], v["views"][0]["edges"]))

    path = os.path.join(a.out, "plate_top.svg")
    if os.path.exists(path): os.remove(path)
    w = call("cad_drawing", {"action": "face", "feature": plate, "face": top["name"], "path": path, "label": "check plate"})
    svg = open(path, encoding="utf-8").read() if os.path.exists(path) else ""
    mw = re.search(r'width="([\d.]+)mm" height="([\d.]+)mm"', svg)
    record(mw and near(float(mw.group(1)), 64, 0.01) and near(float(mw.group(2)), 44 + 7, 0.01) and "<path" in svg, "SVG written in mm (60 x 40 plus margin and label)")
    again = call("cad_drawing", {"action": "face", "feature": plate, "face": top["name"], "path": path}, allow=True)
    rel = call("cad_drawing", {"action": "face", "feature": plate, "face": top["name"], "path": "plate.svg"}, allow=True)
    record(not again.get("ok", True) and not rel.get("ok", True), "existing file needs overwrite; relative path rejected")
    call("cad_drawing", {"action": "view", "feature": plate, "views": ["front", "top", "right", "iso"], "hidden": True, "path": os.path.join(a.out, "plate_views.svg"), "overwrite": True})

    errs = [call("cad_drawing", {"action": "face", "feature": "nope", "faceIndex": 0}, allow=True),
            call("cad_drawing", {"action": "face", "feature": plate}, allow=True),
            call("cad_drawing", {"action": "face", "feature": plate, "faceIndex": wall[0]["index"]}, allow=True) if wall else {"ok": True},
            call("cad_drawing", {"action": "view", "feature": plate, "views": ["sideways"]}, allow=True)]
    record(all(not e.get("ok", True) for e in errs), "unknown body, missing face, curved face and unknown view are refused")

    if a.part:
        call("cad_ui", {"action": "document", "operation": "open", "path": a.part, "discard": True})
        p = call("cad_drawing", {"action": "face", "feature": a.feature, "faceIndex": a.face_index,
                                 "path": os.path.join(a.out, os.path.splitext(os.path.basename(a.part))[0] + "_face%d.svg" % a.face_index), "overwrite": True}, allow=True)
        record(p.get("ok") and p["holes"] >= 1, "real part face outline has openings (%s x %s mm, %s holes)" % (p.get("widthMm"), p.get("heightMm"), p.get("holes")))

    failed = [l for ok, l in results if not ok]
    print("%d/%d passed" % (len(results) - len(failed), len(results)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
