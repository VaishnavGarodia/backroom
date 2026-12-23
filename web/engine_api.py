#!/usr/bin/env python3
"""Puts the players and engines of this machine on the network.

    POKER_ENGINE_KEY=... python3 web/engine_api.py [--host 127.0.0.1] [--port 8090]
                                                   [--load six-100bb-river-search] [--log-dir logs]

A table anywhere seats a `remote` player (src/agents/remote.h) that posts
each decision here and gets the action back:

    POST /decide            one request as JSON; the answer as JSON
    GET  /decide/<ticket>   the answer to a request that was still being thought about
    GET  /players           the players that can be asked for
    GET  /health            {"ok": true}; needs no key

A caller that plays against a clock does not have to hold a request open for
however long the engine thinks. It says how long it can wait for this reply
("wait_ms") and what its limits for the decision are ("think_ms", and
"think_bank_ms" if it has a time bank). If the engine is still thinking when
the wait is up, the reply is {"pending": true, "ticket": ..., "extend": ...}
and the caller asks again with GET /decide/<ticket>?wait_ms=.... "extend" is
true once the engine is going past the caller's usual limit, which is the
moment to start the time bank. src/agents/remote.h has the format of a request.

Every call but /health needs "Authorization: Bearer <key>". The key comes
from the environment and is never logged. Decisions are answered one at a
time: a search uses the whole machine.

With --log-dir every decision is written down, one line of JSON each, in
<dir>/<UTC date>.jsonl: when it came, the whole request (the hand, the table
and hand numbers, the limits), the whole answer, how long it waited for the
engine and how long it took in all, and whether the caller was told to
start its time bank. Requests turned away are written too, with the reason.
A request with "log": false leaves no line. This speaks plain HTTP: put a web
server with HTTPS in front of it before it leaves your own network. Standard
library only.
"""
import argparse
import hmac
import json
import os
import subprocess
import sys
import threading
import time
import secrets
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILT_IN = ["call", "fold", "random", "rules"]
MAX_BODY = 64 * 1024


class EngineProcess:
    """build/engine_server, restarted if it ever dies."""

    def __init__(self, load):
        self.load = load
        self.lock = threading.Lock()
        self.process = None
        with self.lock:
            self.start()

    def start(self):
        command = [str(ROOT / "build" / "engine_server")]
        if self.load:
            command += ["--load", self.load]
        self.process = subprocess.Popen(command, cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def ask(self, line, on_start=None):
        with self.lock:
            # The engine answers one decision at a time. The time a request
            # spent waiting its turn has come off the caller's clock already.
            if on_start:
                line = on_start(line)
            for attempt in range(2):
                if self.process.poll() is not None:
                    self.start()
                try:
                    self.process.stdin.write(line + "\n")
                    self.process.stdin.flush()
                    answer = self.process.stdout.readline()
                    if answer:
                        return answer.strip()
                except (BrokenPipeError, OSError):
                    pass
                self.process.kill()
                self.process.wait()
            return json.dumps({"error": "the engine program stopped"})


class DecisionLog:
    """One line of JSON per decision, in a file per UTC day."""

    def __init__(self, directory):
        self.directory = Path(directory) if directory else None
        self.lock = threading.Lock()
        if self.directory:
            self.directory.mkdir(parents=True, exist_ok=True)

    def write(self, record):
        if not self.directory:
            return
        now = time.time()
        stamp = time.gmtime(now)
        record = {"at": time.strftime("%Y-%m-%dT%H:%M:%S", stamp) + ".%03dZ" % int(now % 1 * 1000), **record}
        try:
            with self.lock, open(self.directory / (time.strftime("%Y-%m-%d", stamp) + ".jsonl"), "a") as out:
                out.write(json.dumps(record, separators=(",", ":")) + "\n")
        except OSError as error:  # a full disk must not stop play
            sys.stderr.write("decision log: %s\n" % error)


LOG = DecisionLog(None)


class Job:
    """One decision being worked on, so a caller can come back for it."""

    def __init__(self, request):
        self.logged = request.pop("log", True) is not False
        self.request = request
        self.arrived = time.monotonic()
        self.started = None
        self.extended = False
        self.done = threading.Event()
        self.answer = None
        self.ticket = secrets.token_urlsafe(12)

    def run(self, engine):
        def with_time_off(_line):
            # Take the wait for the engine off the limits the caller gave.
            self.started = time.monotonic()
            waited = int((self.started - self.arrived) * 1000)
            request = dict(self.request)
            for key in ("think_min_ms", "think_ms", "think_bank_ms"):
                if isinstance(request.get(key), int) and request[key] > 0:
                    request[key] = max(50, request[key] - waited)
            request.pop("wait_ms", None)
            return json.dumps(request, separators=(",", ":"))

        self.answer = engine.ask("", on_start=with_time_off)
        finished = time.monotonic()
        self.done.set()
        if self.logged:
            try:
                answer = json.loads(self.answer) if isinstance(self.answer, str) else self.answer
            except ValueError:
                answer = {"unreadable": str(self.answer)[:500]}
            LOG.write({"request": self.request, "answer": answer,
                       "queued_ms": int(((self.started or finished) - self.arrived) * 1000),
                       "total_ms": int((finished - self.arrived) * 1000), "told_to_extend": self.extended})

    def reply(self, wait_ms):
        """The answer, or what to tell a caller whose wait is up."""
        if self.done.wait(None if wait_ms is None else max(0, wait_ms) / 1000):
            return self.answer
        elapsed = int((time.monotonic() - self.arrived) * 1000)
        usual = self.request.get("think_ms")
        # Past the usual limit (less a little, for the caller to act on it):
        # the engine is using the time bank.
        extend = isinstance(usual, int) and usual > 0 and elapsed >= usual - EXTEND_NOTICE_MS
        self.extended = self.extended or extend
        return {"pending": True, "ticket": self.ticket, "elapsed_ms": elapsed, "extend": extend}


JOBS = {}
JOBS_LOCK = threading.Lock()
EXTEND_NOTICE_MS = 300
KEEP_SECONDS = 180


def remember(job):
    with JOBS_LOCK:
        now = time.monotonic()
        for ticket in [t for t, j in JOBS.items() if now - j.arrived > KEEP_SECONDS]:
            del JOBS[ticket]
        JOBS[job.ticket] = job


class Handler(BaseHTTPRequestHandler):
    server_version = "engines"
    engine = None
    key = ""
    only_players = set()

    def log_message(self, format, *args):  # one short line per request, no bodies
        sys.stderr.write("%s %s\n" % (self.address_string(), format % args))

    def reply(self, status, body):
        data = body.encode() if isinstance(body, str) else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def allowed(self):
        given = self.headers.get("Authorization", "")
        if hmac.compare_digest(given.encode(), ("Bearer " + self.key).encode()):
            return True
        self.reply(401, {"error": "a key is needed"})
        return False

    def do_GET(self):
        if self.path == "/health":
            return self.reply(200, {"ok": True})
        if self.path.startswith("/decide/"):
            if not self.allowed():
                return
            ticket, _, query = self.path[len("/decide/"):].partition("?")
            with JOBS_LOCK:
                job = JOBS.get(ticket)
            if job is None:
                return self.reply(404, {"error": "no such ticket (they are kept for three minutes)"})
            wait_ms = 0
            for part in query.split("&"):
                name, _, value = part.partition("=")
                if name == "wait_ms" and value.isdigit():
                    wait_ms = min(int(value), 120000)
            return self.reply(200, job.reply(wait_ms))
        if self.path == "/players":
            if not self.allowed():
                return
            # Not the players that are themselves asked of another machine.
            names = sorted(p.stem for p in (ROOT / "players").glob("*.txt")
                           if not any(line.split()[:1] == ["remote"] for line in p.read_text().splitlines()))
            return self.reply(200, {"players": BUILT_IN + names})
        self.reply(404, {"error": "not found"})

    def do_POST(self):
        if self.path != "/decide":
            return self.reply(404, {"error": "not found"})
        if not self.allowed():
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            length = -1
        if length <= 0 or length > MAX_BODY:
            return self.reply(400, {"error": "bad request size"})
        body = self.rfile.read(length).decode("utf-8", "replace")
        try:
            request = json.loads(body)
        except ValueError:
            return self.reply(400, {"error": "the request is not JSON"})
        if not isinstance(request, dict) or any(isinstance(v, (dict, list)) for v in request.values()):
            return self.reply(400, {"error": "the request must be one flat object"})
        logged = request.get("log", True) is not False
        # --only-players: turn away table sizes this machine has no good engine for.
        if Handler.only_players and request.get("players") not in Handler.only_players:
            if logged:
                LOG.write({"request": request, "refused": "this machine does not answer for that many players"})
            return self.reply(503, {"error": "this machine only answers for %s players"
                                             % " or ".join(str(n) for n in sorted(Handler.only_players))})
        wait_ms = request.get("wait_ms")
        if wait_ms is not None and (not isinstance(wait_ms, int) or isinstance(wait_ms, bool) or wait_ms < 0):
            if logged:
                LOG.write({"request": request, "refused": "bad wait_ms"})
            return self.reply(400, {"error": "wait_ms must be a whole number of milliseconds"})
        job = Job(request)
        remember(job)
        threading.Thread(target=job.run, args=(self.engine,), daemon=True).start()
        # Without wait_ms the reply is the answer, however long it takes, as before.
        self.reply(200, job.reply(None if wait_ms is None else min(wait_ms, 120000)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8090)
    parser.add_argument("--load", default="", help="players to make ready before the first request, comma separated")
    parser.add_argument("--only-players", default="", help="answer only hands with these numbers of players, comma separated")
    parser.add_argument("--log-dir", default="", help="write every decision here, one line of JSON each, a file per day")
    args = parser.parse_args()
    global LOG
    LOG = DecisionLog(args.log_dir)
    Handler.only_players = {int(n) for n in args.only_players.split(",") if n.strip()}
    key = os.environ.get("POKER_ENGINE_KEY", "")
    if len(key) < 16:
        sys.exit("set POKER_ENGINE_KEY to a key of at least 16 characters")
    Handler.key = key
    Handler.engine = EngineProcess(args.load)
    print(f"engines on http://{args.host}:{args.port}", file=sys.stderr)
    ThreadingHTTPServer((args.host, args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
