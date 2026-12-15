"""Drives the running DjehutiCAD through its local automation API to exercise Manufacturing Layout 3-D placement.

Start DjehutiCAD first (it writes %APPDATA%\\DjehutiCAD\\agent-api.json), then:  python tools/cad_api/layout_pose_workflow.py OUTDIR
Builds a hollow housing and a gripper, opens Manufacturing Layout, raises and compound-rotates a copy, places it on the plate, and writes PNGs:
1 inspector, 2 selected part with the 3-D gizmo, 3 compound-angle rotation, 4 the angled part placed on the plate, 5 the arrangement.
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from client import Client  # noqa: E402

out = Path(sys.argv[1] if len(sys.argv) > 1 else "layout-pose-workflow").resolve()
out.mkdir(parents=True, exist_ok=True)
client = Client()
failures = []


def step(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else "  :: " + str(detail)[:300]), flush=True)
    if not ok:
        failures.append(name)


def ui(action, **kw):
    return client.call("cad_ui", {"action": action, **kw}, allow_failure=True)


def lay(action, **kw):
    return client.call("cad_layout", {"action": action, **kw}, allow_failure=True)


def picture(name):
    gpu = out / (name + ".gpu.png")
    final = out / (name + ".png")
    for f in (gpu, final):
        if f.exists():
            f.unlink()
    lay("capture", path=str(gpu))
    for _ in range(40):
        time.sleep(0.5)
        if gpu.exists() and gpu.stat().st_size > 1000:
            break
    time.sleep(1.0)
    reply = lay("compose", gpu=str(gpu), path=str(final))
    step("picture " + name, reply.get("ok") and final.exists(), reply.get("error"))


def item(state, item_id):
    return next(i for i in state["items"] if i["id"] == item_id)


ui("document", operation="new", discard=True)
block = client.call("cad_create_box", {"width": 80, "depth": 40, "height": 25})["id"]
cavity = client.call("cad_create_box", {"width": 70, "depth": 30, "height": 22})["id"]
client.call("cad_set_placement", {"id": cavity, "x": 5, "y": 5, "z": 0})
housing = client.call("cad_boolean", {"operation": "subtract", "first": block, "second": cavity})["id"]
gripper = client.call("cad_create_box", {"width": 30, "depth": 20, "height": 10})["id"]
client.call("cad_set_placement", {"id": gripper, "x": 120, "y": 0, "z": 0})
ui("select", id=housing); ui("set", field="name", value="Housing"); ui("click", button="apply")
ui("select", id=gripper); ui("set", field="name", value="Gripper"); ui("click", button="apply")
ui("command", command="layout")
time.sleep(4)
state = lay("set_sources", ids=[housing, gripper])
step("housing and gripper chosen", state.get("ok") and len(state["parts"]) == 2, state.get("error"))
state = lay("set_quantity", part=housing, quantity=2)
state = lay("arrange")
ids = [i["id"] for i in state["items"] if i["part"] == housing]
step("two housing copies and a gripper are arranged", len(ids) == 2 and len(state["items"]) == 3, state.get("error"))

# 1: the inspector with a selected copy
lay("select_item", item=ids[0])
picture("1-inspector")

# raise the copy: it is not forced back to the plate
state = lay("set_pose", item=ids[0], x=90, y=90, z=30)
step("the copy is raised above the plate", abs(item(state, ids[0])["z"] - 30) < 1e-6 and not item(state, ids[0]).get("issues"), item(state, ids[0]))
picture("2-selected-gizmo")

# 3: compound rotation
state = lay("set_rotation", item=ids[0], x=30, y=45, z=15)
it = [i for i in state["items"] if i["id"] == ids[0]][0]
step("a 30/45/15 degree compound rotation is applied and stays at its height", abs(it["rotX"] - 30) < 1e-6 and abs(it["rotY"] - 45) < 1e-6 and abs(it["rotation"] - 15) < 1e-6 and abs(it["z"] - 30) < 1e-6, it)
step("the tilted raised part is valid (support is not an error)", not it.get("issues"), it.get("issues"))
picture("3-compound-rotation")

# 4: place on plate
state = lay("place_on_plate", item=ids[0])
it = [i for i in state["items"] if i["id"] == ids[0]][0]
step("Place on Plate lowers the angled part, keeping its orientation", abs(it["z"]) < 1e-6 and abs(it["rotX"] - 30) < 1e-6 and abs(it["rotY"] - 45) < 1e-6, it)
picture("4-placed-on-plate")

# 5: the arrangement; second copy lies on its side
lay("select_item", item=ids[1])
lay("turn", item=ids[1], axis="x", degrees=180, allCopies=False)
state = lay("place_on_plate", item=ids[1])
state = lay("arrange")
picture("5-arrangement")

# history and persistence
client.call("cad_undo", {}, allow_failure=True)
client.call("cad_redo", {}, allow_failure=True)
state = lay("state")
step("undo and redo leave the layout consistent", len(state["items"]) == 3, state.get("status"))
path = str(out / "layout-pose.djo")
step("save", ui("document", operation="save", path=path, overwrite=True).get("ok"))
ui("document", operation="new", discard=True)
step("reopen", ui("document", operation="open", path=path).get("ok"))
time.sleep(2)
state = lay("update")
it = [i for i in state["items"] if i["id"] == ids[0]]
step("placement and angles survive reopening", len(it) == 1 and abs(it[0]["rotX"] - 30) < 1e-6 and abs(it[0]["rotY"] - 45) < 1e-6 and abs(it[0]["z"]) < 1e-6, it)
print("failures:", failures)
sys.exit(1 if failures else 0)
