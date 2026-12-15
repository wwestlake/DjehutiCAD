"""Drives the running DjehutiCAD through its local automation API to exercise individual object visibility and the mesh report tool.

Start DjehutiCAD first (it writes %APPDATA%\\DjehutiCAD\\agent-api.json), then:  python tools/cad_api/visibility_workflow.py OUTDIR
Covers: Hide/Show from the selected object's form (bodies and sketches), Hide Selected / Show Selected / Isolate Selected / Show All Objects
(View menu commands, also usable through cad_ui), single-step Undo, persistence through save and reopen, hidden objects still taking part in
modeling, and the cad_mesh report at several quality levels. Captures PNGs of the model view into OUTDIR.
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from client import Client  # noqa: E402

out = Path(sys.argv[1] if len(sys.argv) > 1 else "visibility-workflow")
out.mkdir(parents=True, exist_ok=True)
client = Client()
failures = []


def step(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else "  :: " + str(detail)[:300]), flush=True)
    if not ok:
        failures.append(name)


def ui(action, **kw):
    return client.call("cad_ui", {"action": action, **kw}, allow_failure=True)


def vis():
    return {f["id"]: f["visible"] for f in ui("state").get("state", {}).get("features", [])}


def capture(name):
    ui("camera", operation="set", view=-1, yawDeg=-30, pitchDeg=40)
    ui("camera", operation="fit", view=-1)
    time.sleep(2.5)
    reply = ui("camera", operation="capture", view=-1, path=str((out / name).resolve()), overwrite=True)
    step("capture " + name, reply.get("ok"), reply.get("error"))


client.call("cad_workspace", {"action": "activate", "workspace": "cad"}, allow_failure=True)
time.sleep(3)
ui("document", operation="new", discard=True)
a = client.call("cad_create_box", {"width": 30, "depth": 30, "height": 12})["id"]
b = client.call("cad_create_box", {"width": 30, "depth": 30, "height": 12})["id"]
c = client.call("cad_create_cylinder", {"radius": 12, "height": 20})["id"]
client.call("cad_set_placement", {"id": b, "x": 45, "y": 0, "z": 0})
client.call("cad_set_placement", {"id": c, "x": 105, "y": 15, "z": 0})
sk = client.call("cad_create_sketch", {"plane": "XY", "offset": 0})["id"]
step("test objects", all([a, b, c, sk]) and all(vis().values()), vis())
capture("v1-all-visible.png")

# Hide / Show on the selected body's form
ui("select", id=b)
reply = ui("click", button="visibility")
step("Hide from the body form hides only that body", reply.get("ok") and vis() == {a: True, b: False, c: True, sk: True}, vis())
capture("v2-one-hidden.png")
reply = ui("click", button="visibility")
step("Show from the same button restores it", reply.get("ok") and vis()[b], vis())

# Sketches have the control too
ui("select", id=sk)
fields = [f["id"] for f in ui("state")["state"].get("fields", [])]
step("a sketch's form has Hide/Show", "visibility" in fields, fields)
reply = ui("click", button="visibility")
step("a sketch can be hidden and the rest is untouched", reply.get("ok") and not vis()[sk] and vis()[a] and vis()[b] and vis()[c], vis())
ui("click", button="visibility")

# View menu commands
ui("select", id=a)
step("Hide Selected", ui("command", command="hideSelected").get("ok") and not vis()[a] and vis()[b], vis())
step("Show Selected", ui("command", command="showSelected").get("ok") and vis()[a], vis())
ui("select", id=c)
step("Isolate Selected hides every other object", ui("command", command="isolateSelected").get("ok") and vis() == {a: False, b: False, c: True, sk: False}, vis())
capture("v3-isolated.png")
step("one Undo reverses the isolation", client.call("cad_undo", {}, allow_failure=True).get("ok") and all(vis().values()), vis())
client.call("cad_redo", {}, allow_failure=True)
step("Show All Objects restores everything", ui("command", command="showAllObjects").get("ok") and all(vis().values()), vis())

# Hidden objects remain available to modeling
ui("select", id=a)
ui("command", command="hideSelected")
ui("select", id=b)
ui("command", command="hideSelected")
reply = client.call("cad_boolean", {"operation": "union", "first": a, "second": b}, allow_failure=True)
step("a Boolean works on two hidden bodies", reply.get("ok"), reply.get("error"))
union = reply.get("id")
client.call("cad_undo", {}, allow_failure=True)

# Persistence
path = str((out / "visibility.djo").resolve())
step("save", ui("document", operation="save", path=path, overwrite=True).get("ok"))
ui("document", operation="new", discard=True)
step("reopen", ui("document", operation="open", path=path).get("ok"))
v = vis()
step("hidden objects are still hidden after reopening", v.get(a) is False and v.get(b) is False and v.get(c) is True, v)
ui("command", command="showAllObjects")
capture("v4-reopened-all-shown.png")

# Mesh report at several levels
report = client.call("cad_mesh", {"levels": ["game", "standard", "detail"]}, allow_failure=True)
levels = report.get("levels", [])
counts = [lv.get("triangles", 0) for lv in levels]
step("cad_mesh reports three levels with rising triangle counts", report.get("ok") and len(counts) == 3 and counts[0] < counts[1] < counts[2], counts)
print("triangles at game / standard / detail:", counts, flush=True)
print("failures:", failures)
sys.exit(1 if failures else 0)
