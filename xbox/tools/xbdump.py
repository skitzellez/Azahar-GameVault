# xbdump.py on|list|get <dir>: Device Portal crash dumps for XB_FAMILY's newest package (console tests)
import sys, os, json
sys.path.insert(0, r"C:\Users\GamerDad\XboxEmu\XemuUWP\tools")
sys.argv, args = [sys.argv[0], "pkgs"], sys.argv[1:]
import xb
p = xb.newest(); full = p["PackageFullName"]
if args[0] == "on":
    t = xb.token("/api/debug/dump/usermode/crashcontrol")
    print(xb.curl("-X", "POST", "-H", "X-CSRF-Token: " + t, "-H", "Content-Length: 0",
                  xb.B + "/api/debug/dump/usermode/crashcontrol?packageFullName=" + full, "-w", " http %{http_code}"))
    print(xb.curl(xb.B + "/api/debug/dump/usermode/crashcontrol?packageFullName=" + full))
elif args[0] == "list":
    print(xb.curl(xb.B + "/api/debug/dump/usermode/dumps"))
elif args[0] == "get":
    d = json.loads(xb.curl(xb.B + "/api/debug/dump/usermode/dumps"))
    for c in d.get("CrashDumps", []):
        if c.get("PackageFullName") != full: continue
        out = os.path.join(args[1], c["FileName"])
        data = xb.curl(xb.B + "/api/debug/dump/usermode/crashdump?packageFullName=" + full + "&fileName=" + c["FileName"], binary=True, timeout=600)
        open(out, "wb").write(data); print(out, len(data))
