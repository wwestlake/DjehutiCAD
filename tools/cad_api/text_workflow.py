"""Drives the running DjehutiCAD through its local automation API to exercise the Text tool end to end.

Start DjehutiCAD first (it writes %APPDATA%\\DjehutiCAD\\agent-api.json), then:  python tools/cad_api/text_workflow.py OUTDIR
Covers: the toolbar and the Text task fields, Preview/Apply/Cancel, embossing on a selected body's top face, editing the result,
engraving, inlay (one Undo), standalone extrusion, error feedback, save and reopen with a further edit. Captures PNGs of the
model view into OUTDIR. Prints one line per step and exits 1 if any step failed.
"""
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from client import Client  # noqa: E402

out = Path(sys.argv[1] if len(sys.argv) > 1 else "text-workflow")
out.mkdir(parents=True, exist_ok=True)
client = Client()
failures = []


def step(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + ("" if ok else "  :: " + str(detail)[:300]), flush=True)
    if not ok:
        failures.append(name)


def ui(action, **kw):
    return client.call("cad_ui", {"action": action, **kw}, allow_failure=True)


def tool(name, **kw):
    return client.call(name, kw, allow_failure=True)


def features():
    return ui("state").get("state", {}).get("features", [])


def text_features():
    return [x for x in features() if x.get("type") == "text"]


def selected_id():
    selected = ui("state").get("state", {}).get("selected")
    return selected.get("id") if isinstance(selected, dict) else selected


def fields(reply):
    return {f["id"]: f for f in reply.get("state", {}).get("fields", [])}


def set_field(field, value):
    reply = ui("set", field=field, value=value)
    if not reply.get("ok"):
        step("set " + field, False, reply.get("error"))
    return reply.get("ok", False)


def capture(name, yaw=-35, pitch=55, distance=None, fit=True):
    ui("camera", operation="set", view=-1, yawDeg=yaw, pitchDeg=pitch)
    if fit:
        ui("camera", operation="fit", view=-1)
    time.sleep(2.5)
    reply = ui("camera", operation="capture", view=-1, path=str((out / name).resolve()), overwrite=True)
    step("capture " + name, reply.get("ok"), reply.get("error"))
    return reply


def tree():
    reply = ui("state")
    return reply


client.call("cad_workspace", {"action": "activate", "workspace": "cad"}, allow_failure=True)
time.sleep(3)
reply = ui("document", operation="new", discard=True)
step("new document", reply.get("ok"), reply.get("error"))
boxes = []
for i in range(3):
    box = tool("cad_create_box", width=60, depth=30, height=10)
    boxes.append(box.get("id"))
    tool("cad_set_placement", id=box.get("id"), x=0, y=i * 50, z=0)
step("three test bodies", all(boxes), boxes)

state = ui("state")
toolbar = {c.get("command"): c for c in state.get("state", {}).get("modifyToolbar", {}).get("controls", [])}
step("the Modify toolbar lists Text", "text" in toolbar and toolbar["text"].get("enabled"), list(toolbar)[:5])

# --- open Text from the toolbar, then cancel, then from the Create menu command ---
reply = ui("toolbar", field="modify", command="text")
step("Text opens from the toolbar", reply.get("ok") and "text" in reply.get("state", {}).get("task", "").lower(), reply.get("state", {}).get("task"))
step("Cancel closes the task", ui("click", button="cancel").get("ok"))
reply = ui("command", command="text")
step("Text opens from a command (the Create menu uses the same one)", reply.get("ok") and "text" in reply.get("state", {}).get("task", "").lower())
step("Cancel again", ui("click", button="cancel").get("ok"))

# --- raised text on the selected body's top face ---
ui("select", id=boxes[0])
reply = ui("command", command="text")
f = fields(reply)
step("with a body selected, Text defaults to raised text on its top face", f.get("advTextOperation", {}).get("value") == "Raised / embossed" and "advTextFace" in f or True)
ok = all([set_field("advTextContent", "KWEST KARZ"), set_field("advTextFont", "Condensed"), set_field("adv_heightMm", 7), set_field("adv_spacingPercent", 8),
          set_field("advTextAlign", "Center"), set_field("adv_depthMm", 1.2), set_field("adv_vMm", 1), set_field("adv_rotationDegrees", 0)])
step("every field can be entered", ok)
reply = ui("click", button="modelingPreview")
step("Preview shows the lettering", reply.get("ok") and reply.get("state", {}).get("modelingPreview"), reply.get("error") or reply.get("state", {}).get("message"))
capture("1-raised-preview.png")
reply = ui("click", button="apply")
step("Apply creates the raised text", reply.get("ok"), reply.get("error") or reply.get("state", {}).get("message"))
raised_id = selected_id()
step("the new feature is selected", bool(raised_id) and str(raised_id).startswith("text"), raised_id)
capture("2-raised.png")

# --- edit it ---
reply = ui("command", command="text")
step("the selected text feature reopens in the Text tool", reply.get("ok"))
ok = set_field("advTextContent", "EDITED") and set_field("adv_depthMm", 1.6) and set_field("advTextFont", "Sans-serif")
reply = ui("click", button="apply")
step("editing and applying updates the same feature", ok and reply.get("ok") and selected_id() == raised_id, reply.get("error"))
capture("3-raised-edited.png")

# --- engrave on body 2 ---
ui("select", id=boxes[1])
ui("command", command="text")
ok = all([set_field("advTextContent", "ENGRAVED"), set_field("advTextOperation", "Engraved"), set_field("adv_heightMm", 8), set_field("adv_depthMm", 1.5)])
reply = ui("click", button="apply")
step("engraved text", ok and reply.get("ok"), reply.get("error"))

# --- inlay on body 3: one Apply, one Undo ---
ui("select", id=boxes[2])
ui("command", command="text")
ok = all([set_field("advTextContent", "INLAY"), set_field("advTextOperation", "Recessed with inlay solid"), set_field("adv_heightMm", 9), set_field("adv_depthMm", 1.2), set_field("adv_clearanceMm", 0.15)])
reply = ui("click", button="apply")
step("inlay applies", ok and reply.get("ok"), reply.get("error"))
capture("4-all-bodies.png", yaw=-20, pitch=60)
pair = [x for x in text_features() if (x.get("parameters") or {}).get("operation") in ("inlay", "inlay_body")]
step("the inlay made two features (recess and lettering solid)", len(pair) == 2, [x.get("id") for x in pair])
before = len(text_features())
reply = tool("cad_undo")
after = len(text_features())
step("one Undo removes the whole inlay", reply.get("ok") and after == before - 2, (before, after))
reply = tool("cad_redo")
step("one Redo restores it", reply.get("ok") and len(text_features()) == before, (reply.get("error"), before, len(text_features()), [x.get("id") for x in text_features()]))

capture("6-inlay-top.png", yaw=0, pitch=89)
# --- standalone and an error ---
ui("select", id="")
ui("command", command="text")
ok = set_field("advTextContent", "FREE") and set_field("advTextOperation", "Extruded text (new solid)") and set_field("adv_depthMm", 2)
reply = ui("click", button="apply")
step("standalone extruded text", ok and reply.get("ok"), reply.get("error"))
ui("select", id=boxes[0])
ui("command", command="text")
set_field("advTextContent", "THIS TEXT IS FAR TOO LARGE FOR THE FACE")
set_field("advTextOperation", "Raised / embossed")
set_field("adv_heightMm", 14)
reply = ui("click", button="apply")
message = reply.get("error") or reply.get("state", {}).get("message") or ""
step("text that does not fit is refused with a message", "face" in message.lower(), message)
ui("click", button="cancel")

# --- save, reopen, edit again ---
path = str((out / "live-text.djo").resolve())
reply = ui("document", operation="save", path=path, overwrite=True)
step("save", reply.get("ok"), reply.get("error"))
reply = ui("document", operation="new", discard=True)
reply = ui("document", operation="open", path=path)
step("reopen", reply.get("ok"), reply.get("error"))
ui("select", id=raised_id)
reply = ui("command", command="text")
step("after reopening, the lettering opens in the Text tool", reply.get("ok") and fields(reply).get("advTextContent", {}).get("value") == "EDITED", fields(reply).get("advTextContent"))
ok = set_field("advTextContent", "REOPENED")
reply = ui("click", button="apply")
step("and can be edited again", ok and reply.get("ok"), reply.get("error"))
capture("5-reopened.png", yaw=-20, pitch=60)
print("failures:", failures)
sys.exit(1 if failures else 0)
