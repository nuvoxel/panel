#!/usr/bin/env python3
"""panelctl — talk to a NuVoxel Panel's HTTP API (/api/v1). Python standard library only.

  panelctl.py info     HOST                      read-only state (no token needed)
  panelctl.py log      HOST [-f]                 the panel's recent log (-f follows it)
  panelctl.py auth     HOST                      check the token
  panelctl.py push     HOST [--bin FILE]         upload firmware, wait for the restart
  panelctl.py reboot   HOST                      restart the panel (refused unless idle)
  panelctl.py wifi     HOST                      the panel's Wi-Fi settings
  panelctl.py wifi     HOST --ssid NAME [--password-prompt | --password-env VAR | --open | --keep]
  panelctl.py wifi     HOST --clear
  panelctl.py pair     HOST accept|forget        pair with the attached machine / forget it
  panelctl.py pair     HOST [--name N] [--wifi-ip A.B.C.D]
  panelctl.py hostname HOST NAME|auto

HOST is an address or name, optionally with :port (default 80).
Token (for everything but info): $FILLA_PANEL_TOKEN, else --token-file
(default ~/.config/fillapanel/token). It is sent as "Authorization: Bearer ...".
Without one, calls go out unauthenticated, which an open panel (no token set) accepts.
These change the PANEL only; nothing here sends anything to the machine.
"""
import argparse
import getpass
import http.client
import json
import os
import struct
import sys
import time

DEFAULT_TOKEN_FILE = os.path.expanduser("~/.config/fillapanel/token")


def split_host(host):
    if host.count(":") == 1:
        h, p = host.split(":")
        return h, int(p)
    return host, 80


def token(args):
    t = os.environ.get("FILLA_PANEL_TOKEN")
    if t:
        return t.strip()
    try:
        with open(args.token_file) as f:
            return f.read().strip()
    except OSError:
        return None  # an open panel (no admin token set) needs none


def request(host, method, path, body=None, tok=None, ctype="application/json", timeout=15):
    h, p = split_host(host)
    c = http.client.HTTPConnection(h, p, timeout=timeout)
    headers = {}
    if tok:
        headers["Authorization"] = "Bearer " + tok
    if body is not None:
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        headers["Content-Type"] = ctype
        headers["Content-Length"] = str(len(body))
    c.request(method, path, body=body, headers=headers)
    r = c.getresponse()
    data = r.read()
    c.close()
    try:
        return r.status, json.loads(data or b"{}")
    except ValueError:
        return r.status, {"raw": data.decode(errors="replace")}


def show(status, doc):
    """Print a reply; exit non-zero on a refusal ({"error", "reason", "detail"})."""
    if status >= 300:
        sys.exit(f"HTTP {status}: {doc.get('error', '?')} ({doc.get('detail', '-')}): {doc.get('reason', doc)}")
    print(json.dumps(doc, indent=2) if set(doc) - {"message"} else doc.get("message", ""))


def image_info(path):
    """Project name and version from an ESP app image's descriptor."""
    with open(path, "rb") as f:
        head = f.read(24 + 8 + 256)
    if len(head) < 288 or head[0] != 0xE9:
        sys.exit(f"{path}: not an ESP app image")
    d = head[32:]
    magic = struct.unpack_from("<I", d, 0)[0]
    if magic != 0xABCD5432:
        sys.exit(f"{path}: no app descriptor")
    version = d[16:48].split(b"\0")[0].decode()
    project = d[48:80].split(b"\0")[0].decode()
    return project, version


def cmd_log(args):
    since = 0
    while True:
        h, p = split_host(args.host)
        c = http.client.HTTPConnection(h, p, timeout=15)
        c.request("GET", f"/api/v1/log?since={since}")
        r = c.getresponse()
        text = r.read().decode("utf-8", "replace")
        first = int(r.getheader("X-Log-First") or 0)
        nxt = int(r.getheader("X-Log-Next") or since)
        c.close()
        if since and first > since:
            print(f"[... {first - since} bytes of log overwritten ...]")
        sys.stdout.write(text)
        sys.stdout.flush()
        since = nxt
        if not args.follow:
            return
        time.sleep(1)


def cmd_info(args):
    show(*request(args.host, "GET", "/api/v1/info"))


def cmd_push(args):
    tok = token(args)
    project, version = image_info(args.bin)
    size = os.path.getsize(args.bin)
    st, info = request(args.host, "GET", "/api/v1/info")
    if st != 200:
        sys.exit(f"{args.host}: /api/v1/info answered HTTP {st}")
    panel = info.get("panel", {})
    if info.get("product") not in ("NuVoxel Panel", "FillaPanel") or panel.get("project") != project:
        sys.exit(f"refusing: image is '{project}', {args.host} runs '{panel.get('project')}'")
    idle = info.get("idle", {})
    if not idle.get("ok", False):
        sys.exit(f"the panel refuses updates now ({idle.get('detail')}): {idle.get('reason')}")
    print(f"{args.host}: {info.get('id')} running {info.get('version')} from {panel.get('partition')}")
    print(f"uploading {args.bin} ({project} {version}, {size} bytes)")

    h, p = split_host(args.host)
    c = http.client.HTTPConnection(h, p, timeout=60)
    c.putrequest("POST", "/api/v1/ota")
    if tok:
        c.putheader("Authorization", "Bearer " + tok)
    c.putheader("Content-Type", "application/octet-stream")
    c.putheader("Content-Length", str(size))
    c.endheaders()
    sent = 0
    t0 = time.time()
    try:
        with open(args.bin, "rb") as f:
            while True:
                chunk = f.read(16384)
                if not chunk:
                    break
                c.send(chunk)
                sent += len(chunk)
                print(f"\r  {sent * 100 // size:3d}%  {sent // 1024} KiB", end="", flush=True)
    except (BrokenPipeError, ConnectionResetError):
        print()   # the panel refused mid-upload; its reply says why
    else:
        print(f"  ({time.time() - t0:.1f} s)")
    r = c.getresponse()
    data = r.read()
    try:
        doc = json.loads(data)
    except ValueError:
        doc = {"raw": data.decode(errors="replace")}
    if r.status != 200:
        show(r.status, doc)
    print(doc.get("message", ""))
    if doc.get("restart") == "deferred" or args.no_wait:
        return
    wait_for_version(args.host, version, info.get("uptimeS"))


def wait_for_version(host, version, old_uptime, timeout=240):
    print("waiting for the panel to restart", end="", flush=True)
    deadline = time.time() + timeout
    seen_down = False
    while time.time() < deadline:
        time.sleep(2)
        try:
            st, info = request(host, "GET", "/api/v1/info", timeout=3)
        except OSError:
            seen_down = True
            print(".", end="", flush=True)
            continue
        if st != 200:
            continue
        p = info.get("panel", {})
        if info.get("version") == version and (seen_down or info.get("uptimeS", 1e9) < (old_uptime or 1e9)):
            print(f"\nup: {info.get('version')} from {p.get('partition')} ({p.get('imageState')})")
            if p.get("imageState") == "pending-verify":
                print("the panel marks it valid once its screen, HTTP API and network are up")
            return
        print(".", end="", flush=True)
    sys.exit("\npanel did not come back on the new version in time (it may have rolled back)")


def cmd_auth(args):
    show(*request(args.host, "GET", "/api/v1/auth", tok=token(args)))


def cmd_reboot(args):
    show(*request(args.host, "POST", "/api/v1/reboot", tok=token(args)))


def cmd_wifi(args):
    tok = token(args)
    if args.clear:
        show(*request(args.host, "POST", "/api/v1/wifi", body={"clear": True}, tok=tok))
    elif args.ssid:
        if args.open or args.keep:
            pw = ""   # "" = open network, or keep the stored password when the SSID is unchanged
        elif args.password_env:
            pw = os.environ.get(args.password_env, "")
        else:
            pw = getpass.getpass(f"password for '{args.ssid}' (blank: open network): ")
        show(*request(args.host, "POST", "/api/v1/wifi", body={"ssid": args.ssid, "password": pw}, tok=tok))
    else:
        show(*request(args.host, "GET", "/api/v1/wifi", tok=tok))


def cmd_pair(args):
    body = {}
    if args.action:
        body["action"] = args.action
    if args.name:
        body["name"] = args.name
    if args.wifi_ip:
        body["wifiIp"] = args.wifi_ip
    if not body:
        sys.exit("give accept, forget, --name or --wifi-ip")
    show(*request(args.host, "POST", "/api/v1/machine/pair", body=body, tok=token(args)))


def cmd_hostname(args):
    name = None if args.name == "auto" else args.name
    show(*request(args.host, "POST", "/api/v1/hostname", body={"hostname": name}, tok=token(args)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--token-file", default=DEFAULT_TOKEN_FILE)
    sp = ap.add_subparsers(dest="cmd", required=True)
    s = sp.add_parser("info"); s.add_argument("host"); s.set_defaults(fn=cmd_info)
    s = sp.add_parser("log"); s.add_argument("host"); s.add_argument("-f", "--follow", action="store_true"); s.set_defaults(fn=cmd_log)
    s = sp.add_parser("push"); s.add_argument("host")
    s.add_argument("--bin", default=os.path.join(os.path.dirname(__file__), "..", "build", "filla_panel.bin"))
    s.add_argument("--no-wait", action="store_true"); s.set_defaults(fn=cmd_push)
    s = sp.add_parser("auth"); s.add_argument("host"); s.set_defaults(fn=cmd_auth)
    s = sp.add_parser("reboot"); s.add_argument("host"); s.set_defaults(fn=cmd_reboot)
    s = sp.add_parser("wifi"); s.add_argument("host"); s.add_argument("--ssid")
    g = s.add_mutually_exclusive_group()
    g.add_argument("--password-env"); g.add_argument("--password-prompt", action="store_true")
    g.add_argument("--open", action="store_true"); g.add_argument("--keep", action="store_true")
    g.add_argument("--clear", action="store_true")
    s.set_defaults(fn=cmd_wifi)
    s = sp.add_parser("pair"); s.add_argument("host"); s.add_argument("action", nargs="?", choices=["accept", "forget"])
    s.add_argument("--name"); s.add_argument("--wifi-ip"); s.set_defaults(fn=cmd_pair)
    s = sp.add_parser("hostname"); s.add_argument("host"); s.add_argument("name"); s.set_defaults(fn=cmd_hostname)
    args = ap.parse_args()
    try:
        args.fn(args)
    except OSError as e:
        sys.exit(f"{args.host}: {e}")


if __name__ == "__main__":
    main()
