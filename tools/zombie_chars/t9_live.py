"""Control a Blender window through its add-on's local socket (127.0.0.1:9877).

    python t9_live.py ping
    python t9_live.py scene
    python t9_live.py run <script.py> [key=value ...]
    python t9_live.py shot <out.png> [max_size]
"""
import json
import socket
import sys

HOST, PORT = "127.0.0.1", 9877


def call(kind, params=None, timeout=600.0):
    payload = json.dumps({"type": kind, "params": params or {}}).encode("utf-8")
    with socket.create_connection((HOST, PORT), timeout=10.0) as sock:
        sock.settimeout(timeout)
        sock.sendall(payload)
        buffer = b""
        while True:
            chunk = sock.recv(65536)
            if not chunk:
                break
            buffer += chunk
            try:
                return json.loads(buffer.decode("utf-8"))
            except (json.JSONDecodeError, UnicodeDecodeError):
                continue
    raise RuntimeError("connection closed before a full reply: %r" % buffer[:200])


def run_code(code, timeout=600.0):
    reply = call("execute_code", {"code": code}, timeout)
    if reply.get("status") != "success":
        raise RuntimeError(reply.get("message") or json.dumps(reply)[:4000])
    return reply["result"].get("result", "")


def main():
    cmd = sys.argv[1]
    if cmd == "ping":
        print(call("ping"))
    elif cmd == "scene":
        print(json.dumps(call("get_scene_info"), indent=1)[:6000])
    elif cmd == "run":
        args = dict(a.split("=", 1) for a in sys.argv[3:])
        with open(sys.argv[2], encoding="utf-8") as f:
            source = f.read()
        print(run_code("ARGS = %r\n%s" % (args, source)))
    elif cmd == "shot":
        size = int(sys.argv[3]) if len(sys.argv) > 3 else 1200
        print(call("get_viewport_screenshot", {"filepath": sys.argv[2], "max_size": size, "format": "png"}))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
