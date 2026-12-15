"""Drives the running DjehutiCAD through its local automation API to exercise Manufacturing Layout source parts, model synchronisation and orientation.

Start DjehutiCAD first (it writes %APPDATA%\\DjehutiCAD\\agent-api.json), then:  python tools/cad_api/layout_workflow.py OUTDIR
The reported workflow: a hollow OuterHousing (a Boolean) and a RubberGripper, plus a stray visible body and intermediate construction bodies.
Chooses the source parts, orients the housing upside down, replicates it, edits the model (renames, a geometry change, a further cut that
replaces the housing body, a deleted body), refreshes the layout, then saves and reopens. Writes PNGs of the layout and of the Sources dialog.
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from client import Client  # noqa: E402

out = Path(sys.argv[1] if len(sys.argv) > 1 else "layout-workflow").resolve()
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


def rename(feature, name):
    ui("select", id=feature)
    ui("set", field="name", value=name)
    return ui("click", button="apply").get("ok")


def part(state, pid):
    return next((p for p in state.get("parts", []) if p["id"] == pid), None)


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


ui("document", operation="new", discard=True)
# --- the model: a hollow housing (a Boolean), a gripper, and a stray visible body ---
block = client.call("cad_create_box", {"width": 80, "depth": 40, "height": 25})["id"]
cavity = client.call("cad_create_box", {"width": 70, "depth": 30, "height": 25})["id"]
client.call("cad_set_placement", {"id": cavity, "x": 5, "y": 5, "z": 3})   # open top, 3 mm floor: printed open end down once flipped
housing = client.call("cad_boolean", {"operation": "subtract", "first": block, "second": cavity})["id"]
gripper = client.call("cad_create_box", {"width": 30, "depth": 20, "height": 10})["id"]
client.call("cad_set_placement", {"id": gripper, "x": 120, "y": 0, "z": 0})
scratch = client.call("cad_create_box", {"width": 15, "depth": 15, "height": 15})["id"]
client.call("cad_set_placement", {"id": scratch, "x": 160, "y": 0, "z": 0})
rename(housing, "OuterHousing"); rename(gripper, "RubberGripper"); rename(scratch, "Scratch pad")
step("model built: housing, gripper, scratch body and two intermediate bodies", all([block, cavity, housing, gripper, scratch]))

ui("command", command="layout")
time.sleep(4)
state = lay("update")
step("Manufacturing Layout opens and takes the finished bodies", state.get("ok") and len(state["parts"]) == 3, state.get("error") or len(state.get("parts", [])))
kinds = {s["id"]: s["kind"] for s in state["sources"]}
step("sources are told apart: finished / intermediate", kinds.get(housing) == "finished" and kinds.get(block) == "intermediate" and kinds.get(cavity) == "intermediate", kinds)
lay("sources_image", path=str(out / "1-sources-default.png"))

# --- choose the intended parts ---
state = lay("set_sources", ids=[housing, gripper])
step("the two intended parts are chosen and the stray body is excluded", state.get("ok") and sorted(p["id"] for p in state["parts"]) == sorted([housing, gripper]), state.get("error"))
lay("sources_image", path=str(out / "2-sources-chosen.png"))

# --- orientation and replication ---
state = lay("set_quantity", part=housing, quantity=3)
state = lay("flip", part=housing)
state = lay("set_quantity", part=housing, quantity=5)
step("the housing is upside down on all 5 copies, set once", part(state, housing)["orientX"] == 180 and part(state, housing)["quantity"] == 5 and len([i for i in state["items"] if i["part"] == housing]) == 5, part(state, housing))
state = lay("arrange")
picture("3-layout-oriented")

# --- the model changes under the layout ---
rename(housing, "Outer Housing rev B"); rename(gripper, "Rubber gripper")
state = lay("update")
step("after renaming both bodies the layout still shows both, by their new names", len(state["parts"]) == 2 and part(state, housing)["name"] == "Outer Housing rev B" and part(state, housing)["sourceState"] == "ok", [p["name"] for p in state["parts"]])
cutter = client.call("cad_create_box", {"width": 100, "depth": 40, "height": 4})["id"]
client.call("cad_set_placement", {"id": cutter, "x": 0, "y": 0, "z": -1})
cut = client.call("cad_boolean", {"operation": "subtract", "first": housing, "second": cutter}, allow_failure=True)
step("the housing is edited into a new body with its bottom removed", cut.get("ok"), cut.get("error"))
opened = cut.get("id")
rename(opened, "OuterHousing (open)")
time.sleep(1.5)
state = lay("state")
step("the layout follows the edit to the new body, keeping quantity and orientation", part(state, opened) is not None and part(state, opened)["quantity"] == 5 and part(state, opened)["orientX"] == 180 and part(state, opened)["sourceState"] == "replaced", state.get("status"))
state = lay("update")
step("Update from Model stores it and says what happened", "follows" in state["status"] or "Updated" in state["status"], state["status"])
picture("4-layout-after-edit")

client.call("cad_undo", {}, allow_failure=True)
client.call("cad_redo", {}, allow_failure=True)
state = lay("state")
step("undo and redo leave the layout consistent", part(state, opened) is not None, state.get("status"))

# --- a source is deleted ---
ui("select", id=gripper)
ui("click", button="delete")
time.sleep(1.5)
state = lay("update")
step("a deleted CAD body is reported as missing, not dropped silently", part(state, gripper) is not None and part(state, gripper)["sourceState"] == "missing" and len(state["parts"]) == 2, [p.get("sourceState") for p in state["parts"]])
step("the status line explains it", "deleted" in state["status"] or "missing" in state["status"], state["status"])
lay("sources_image", path=str(out / "5-sources-with-missing.png"))
picture("5-layout-missing-source")
state = lay("remove_source", id=gripper)
step("the missing source can be removed on purpose", state.get("ok") and len(state["parts"]) == 1, state.get("error"))

# --- save and reopen ---
path = str(out / "layout-workflow.djo")
step("save", ui("document", operation="save", path=path, overwrite=True).get("ok"))
ui("document", operation="new", discard=True)
step("reopen", ui("document", operation="open", path=path).get("ok"))
time.sleep(2)
state = lay("update")
p = part(state, opened)
step("source selection, quantity and orientation survive reopening", p is not None and p["quantity"] == 5 and p["orientX"] == 180 and state["sourcesChosen"], p)
picture("6-layout-reopened")
print("failures:", failures)
sys.exit(1 if failures else 0)
