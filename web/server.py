"""Web server for the browser poker table.

Starts the table program (build/table_server) and relays its protocol to the
browser: the page long-polls for events and posts the player's actions. Every
browser gets a table of its own. Standard library only.

    make table
    python3 web/server.py [--port 8765]

It is for play on your own machine: the page is sent every card once a hand is
over, and nothing here checks who is asking. Do not put it on the internet.
"""

import argparse
import json
import os
import secrets
import subprocess
import threading
from http.cookies import CookieError, SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STATIC = Path(__file__).resolve().parent / "static"
BUILT_IN = ["call", "fold", "random", "rules"]
TYPES = {".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8"}


class TableSession:
    """One browser's table program and every event it has produced."""

    def __init__(self):
        self.lock = threading.Condition()
        self.process = None
        self.events = []
        self.session = 0

    def running(self):
        return self.process is not None and self.process.poll() is None

    def start(self, players, stacks, stack, seed):
        with self.lock:
            self.stop_locked()
            self.session += 1
            self.events = []
            command = [str(ROOT / "build" / "table_server"), "--players", ",".join(players),
                       "--stacks", stacks, "--stack", str(stack), "--seed", str(seed)]
            # What the program says about itself (files read, errors) goes to this terminal.
            self.process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
            threading.Thread(target=self.read, args=(self.process, self.session), daemon=True).start()
            self.lock.notify_all()

    def read(self, process, session):
        for line in process.stdout:
            try:
                event = json.loads(line)
            except ValueError:
                continue
            with self.lock:
                if session != self.session:
                    return
                self.events.append(event)
                self.lock.notify_all()
        code = process.wait()
        with self.lock:
            if session == self.session and code != 0:
                self.events.append({"type": "error", "message": "The table program stopped; see the terminal it was started from."})
                self.lock.notify_all()

    def stop_locked(self):
        if self.running():
            self.process.terminate()
        self.process = None

    def send(self, message):
        with self.lock:
            if not self.running():
                return False
            try:
                self.process.stdin.write(json.dumps(message) + "\n")
                self.process.stdin.flush()
                return True
            except OSError:
                return False

    def wait_for_events(self, session, after, timeout=25.0):
        with self.lock:
            self.lock.wait_for(lambda: session != self.session or len(self.events) > after, timeout)
            if session != self.session:
                return {"session": self.session, "events": self.events[:], "reset": True}
            return {"session": self.session, "events": self.events[after:], "reset": False}


SESSIONS = {}
SESSIONS_LOCK = threading.Lock()


def settings(path):
    """The lines of an engine or player file, as lists of words."""
    return [words for words in (line.split("#")[0].split() for line in path.read_text().splitlines()) if words]


def available_players():
    """The players in players/, with what each needs and whether its strategy files are here."""
    players = []
    for path in sorted((ROOT / "players").glob("*.txt")):
        engines = [words[1] if words[0] == "engine" else words[2] for words in settings(path) if words[0] in ("engine", "route")]
        sizes, stacks, ready = set(), set(), True
        for engine in engines:
            engine_path = ROOT / "engines" / engine / "engine.txt"
            if not engine_path.exists():
                ready = False
                continue
            values = {words[0]: words[1] for words in settings(engine_path) if len(words) > 1}
            sizes.add(int(values["players"]))
            stacks.add(int(values["stack"]))
            ready = ready and (ROOT / values["blueprint"]).exists() and (ROOT / values["tables"] / "river.buckets").exists()
        players.append({"name": path.stem, "players": sorted(sizes), "stack": stacks.pop() if len(stacks) == 1 else None, "ready": ready})
    return players


class Handler(BaseHTTPRequestHandler):
    new_cookie = None

    def log_message(self, *args):
        pass

    def table(self):
        """This browser's table, found by cookie. Sets the cookie on a first visit."""
        try:
            cookie = SimpleCookie(self.headers.get("Cookie", ""))
        except CookieError:
            cookie = {}
        sid = cookie["sid"].value if "sid" in cookie else None
        with SESSIONS_LOCK:
            if sid not in SESSIONS:
                sid = secrets.token_urlsafe(24)
                SESSIONS[sid] = TableSession()
                self.new_cookie = f"sid={sid}; Path=/; HttpOnly; SameSite=Strict"
            return SESSIONS[sid]

    def reply(self, body, status=200, kind="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        if self.new_cookie:
            self.send_header("Set-Cookie", self.new_cookie)
            self.new_cookie = None
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        path, _, query = self.path.partition("?")
        params = dict(pair.split("=", 1) for pair in query.split("&") if "=" in pair)
        if path == "/api/players":
            return self.reply({"engine_players": available_players(), "simple_players": BUILT_IN})
        if path == "/api/state":
            table = self.table()
            return self.reply({"session": table.session if table.running() else 0})
        if path == "/api/events":
            try:
                session, after = int(params.get("session", 0)), max(0, int(params.get("after", 0)))
            except ValueError:
                return self.reply({"error": "bad request"}, 400)
            return self.reply(self.table().wait_for_events(session, after))
        target = (STATIC / ("index.html" if path == "/" else path.lstrip("/"))).resolve()
        if STATIC in target.parents and target.is_file():
            return self.reply(target.read_bytes(), kind=TYPES.get(target.suffix, "application/octet-stream"))
        self.reply({"error": "not found"}, 404)

    def do_POST(self):
        try:
            length = int(self.headers.get("Content-Length", 0))
            if not 0 <= length <= 4096:
                return self.reply({"error": "too large"}, 413)
            body = json.loads(self.rfile.read(length) or b"{}")
            if not isinstance(body, dict):
                raise ValueError
        except ValueError:
            return self.reply({"error": "bad request"}, 400)
        table = self.table()
        if self.path == "/api/table":
            players = body.get("players")
            players = [str(p) for p in players] if isinstance(players, list) else []
            known = {"human", *BUILT_IN, *(p["name"] for p in available_players() if p["ready"])}
            if not 2 <= len(players) <= 9 or any(p not in known for p in players):
                return self.reply({"error": "A table needs two to nine players whose strategies are here."}, 400)
            try:
                stack = max(200, min(10 ** 8, int(body.get("stack", 10000))))
            except (TypeError, ValueError):
                return self.reply({"error": "bad stack"}, 400)
            table.start(players, "reset" if body.get("stacks") == "reset" else "carry", stack, secrets.randbelow(1000000007))
            return self.reply({"session": table.session})
        if self.path == "/api/action":
            action = body.get("action")
            if action not in ("fold", "call", "raise"):
                return self.reply({"error": "bad action"}, 400)
            message = {"type": "action", "action": action}
            if action == "raise":
                try:
                    message["to"] = max(0, min(10 ** 9, int(body.get("to", 0))))
                except (TypeError, ValueError):
                    return self.reply({"error": "bad amount"}, 400)
            return self.reply({"ok": table.send(message)})
        if self.path == "/api/next":
            return self.reply({"ok": table.send({"type": "next"})})
        self.reply({"error": "not found"}, 404)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="A poker table in the browser, against the players in players/.")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--host", default="127.0.0.1")
    options = parser.parse_args()
    if not (ROOT / "build" / "table_server").exists():
        raise SystemExit("build/table_server is missing; run `make table`")
    os.chdir(ROOT)
    server = ThreadingHTTPServer((options.host, options.port), Handler)
    server.daemon_threads = True
    print(f"Open http://{options.host}:{options.port} in a browser. Ctrl-C stops it.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        for session in SESSIONS.values():
            with session.lock:
                session.stop_locked()
