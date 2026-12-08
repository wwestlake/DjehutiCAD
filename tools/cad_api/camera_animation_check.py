"""Live check of the camera animation and presentation mode in a running DjehutiCAD.

Checks:
  1. animate validation: rejects empty keys, more than 256 keys, non-increasing seconds, out-of-range pitch.
  2. a 6 s full orbit (yaw +360) runs inside the view: state reports animating, the camera moves while no
     further API calls are made, and it ends exactly on the last key.
  3. stop ends an animation; a following camera set wins.
  4. bounded memory: a repeated 30 s orbit (four times) does not grow the process working set by more than
     LIMIT_MB once the first run has warmed the renderer.
  5. presentation on/off: state reports it; toolbars come back as they were.
usage: python camera_animation_check.py [--scene path.djo]
Leaves the open document unchanged (camera and presentation are display state only).
"""
import argparse, ctypes, ctypes.wintypes as wt, json, sys, time
from client import Client

LIMIT_MB = 64.0


def working_set_mb(pid):
    class PMC(ctypes.Structure):
        _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                    ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                    ("PeakPagefileUsage", ctypes.c_size_t)]
    h = ctypes.windll.kernel32.OpenProcess(0x0410, False, pid)
    pmc = PMC(); pmc.cb = ctypes.sizeof(PMC)
    ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(pmc), pmc.cb); ctypes.windll.kernel32.CloseHandle(h)
    return pmc.PagefileUsage / 1048576.0


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--scene"); ap.add_argument("--pid", type=int, required=True)
    a = ap.parse_args()
    c = Client(); results = []
    def ui(args, allow=False): return c.call("cad_ui", args, allow_failure=allow)
    def cam(): return c.call("cad_ui", {"action": "camera", "operation": "state"})["state"]["camera"]
    def record(ok, label): results.append((bool(ok), label)); print(("PASS " if ok else "FAIL ") + label, flush=True)
    if a.scene: ui({"action": "document", "operation": "open", "path": a.scene, "discard": True})
    ui({"action": "camera", "operation": "fit"})
    bad = [({"keys": []}, "empty keys"), ({"keys": [{"seconds": i} for i in range(257)]}, "257 keys"),
           ({"keys": [{"seconds": 1}, {"seconds": 1}]}, "non-increasing seconds"), ({"keys": [{"seconds": 1, "pitchDeg": 95}]}, "pitch out of range")]
    for extra, label in bad:
        r = ui(dict({"action": "camera", "operation": "animate"}, **extra), allow=True)
        record(not r.get("ok", True), "rejects " + label)
    start = cam(); y0 = start["yawDeg"]
    ui({"action": "camera", "operation": "animate", "keys": [{"seconds": 6, "yawDeg": y0 + 360, "pitchDeg": 20}]})
    time.sleep(0.2); s1 = cam(); time.sleep(1.5); s2 = cam()
    record(s1["animating"] and abs(s2["yawDeg"] - s1["yawDeg"]) > 1, "orbit runs inside the view without further calls")
    time.sleep(5.0); s3 = cam()
    record(not s3["animating"] and abs(((s3["yawDeg"] - y0) + 180) % 360 - 180) < 0.01 and abs(s3["pitchDeg"] - 20) < 0.01, "orbit ends exactly on its last key")
    ui({"action": "camera", "operation": "animate", "keys": [{"seconds": 10, "yawDeg": y0 + 90}]}); time.sleep(0.5)
    ui({"action": "camera", "operation": "stop"}); s4 = cam(); time.sleep(0.5); s5 = cam()
    record(not s4["animating"] and abs(s5["yawDeg"] - s4["yawDeg"]) < 1e-6, "stop freezes the camera")
    ui({"action": "camera", "operation": "animate", "keys": [{"seconds": 10, "yawDeg": y0 + 90}]}); time.sleep(0.3)
    ui({"action": "camera", "operation": "set", "yawDeg": 10, "pitchDeg": 15}); s6 = cam()
    record(not s6["animating"] and abs(s6["yawDeg"] - 10) < 1e-3, "camera set overrides a running animation")
    mem = []
    for run in range(4):
        ui({"action": "camera", "operation": "animate", "keys": [{"seconds": 30, "yawDeg": 10 + 360, "pitchDeg": 15}]})
        while cam()["animating"]: time.sleep(1.0)
        mem.append(working_set_mb(a.pid)); print("  run %d committed %.1f MB" % (run + 1, mem[-1]), flush=True)
    record(max(mem[1:]) - mem[1] <= LIMIT_MB, "bounded memory over repeated orbits (growth %.1f MB, limit %.0f)" % (max(mem[1:]) - mem[1], LIMIT_MB))
    before = c.call("cad_ui", {"action": "camera", "operation": "state"})["state"]
    ui({"action": "presentation", "shown": True}); on = cam()
    if a.scene: ui({"action": "document", "operation": "open", "path": a.scene, "discard": True})
    during = c.call("cad_ui", {"action": "camera", "operation": "state"})["state"]
    record(during["toolbarsOnScreen"] == 0, "no toolbar on screen in presentation, also after a document load (%d shown)" % during["toolbarsOnScreen"])
    ui({"action": "presentation", "shown": False}); off = c.call("cad_ui", {"action": "camera", "operation": "state"})["state"]
    record(on["presentation"] and not off["camera"]["presentation"], "presentation on and off")
    record(before["toolbarsOnScreen"] == off["toolbarsOnScreen"], "same toolbars on screen after presentation (%d before, %d after)" % (before["toolbarsOnScreen"], off["toolbarsOnScreen"]))
    record(before["modifyToolbar"]["visible"] == off["modifyToolbar"]["visible"] and before["snapToolbar"]["visible"] == off["snapToolbar"]["visible"], "toolbars restored after presentation")
    failed = [l for ok, l in results if not ok]
    print("%d/%d passed" % (len(results) - len(failed), len(results)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
