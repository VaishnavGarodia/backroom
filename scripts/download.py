#!/usr/bin/env python3
"""Downloads a trained strategy and the card tables it needs, and checks them.

    python3 scripts/download.py                 what there is, and what is here already
    python3 scripts/download.py six-100bb       one strategy
    python3 scripts/download.py --check         check every file that is here

The list of files, with their sizes and SHA-256 checksums, is weights.json. A
download that stops can be started again and goes on where it was. A file is
put in its place only once its checksum matches. A strategy travels packed with
gzip, since most of it is situations training never reached. Standard library only.
"""

import argparse
import gzip
import hashlib
import json
import os
import shutil
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHUNK = 1 << 22


def show(done, total, started, first):
    seconds = max(time.time() - started, 1e-3)
    rate = (done - first) / seconds
    left = f", {(total - done) / rate / 60:.0f} min left" if rate > 0 and total > done else ""
    print(f"\r  {done / 1e9:.2f} of {total / 1e9:.2f} GB, {rate / 1e6:.0f} MB/s{left}      ", end="", flush=True)


def checksum(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        while block := handle.read(CHUNK):
            digest.update(block)
    return digest.hexdigest()


def fetch(url, target, size):
    """Fetches url into target, going on from whatever part of it is there."""
    part = target.with_name(target.name + ".part")
    part.parent.mkdir(parents=True, exist_ok=True)
    for attempt in range(6):
        have = part.stat().st_size if part.exists() else 0
        if have > size:
            part.unlink()
            have = 0
        if have == size:
            return part
        request = urllib.request.Request(url, headers={"Range": f"bytes={have}-"} if have else {})
        try:
            with urllib.request.urlopen(request, timeout=60) as reply:
                if have and reply.status != 206:  # the server sent the whole file again
                    have = 0
                started, first, shown = time.time(), have, 0.0
                with open(part, "ab" if have else "wb") as out:
                    while block := reply.read(CHUNK):
                        out.write(block)
                        have += len(block)
                        if time.time() - shown > 0.5:
                            shown = time.time()
                            show(have, size, started, first)
                show(have, size, started, first)
                print()
            if have == size:
                return part
            problem = "the connection closed early"
        except urllib.error.HTTPError as error:
            if error.code < 500 and error.code != 429:
                sys.exit(f"\n{url}: the server answered {error.code} {error.reason}")
            problem = f"{error.code} {error.reason}"
        except OSError as error:
            problem = str(error)
        print(f"\n  {problem}; trying again")
        time.sleep(min(30, 2 ** attempt))
    sys.exit("The download keeps failing. Run the same command again to go on where it stopped.")


def unpack(part, target, size):
    """Unpacks part next to target and returns the unpacked file and its checksum."""
    out_path, digest, done = target.with_name(target.name + ".unpacked"), hashlib.sha256(), 0
    started, shown = time.time(), 0.0
    print("  unpacking")
    with gzip.open(part, "rb") as source, open(out_path, "wb") as out:
        while block := source.read(CHUNK):
            out.write(block)
            digest.update(block)
            done += len(block)
            if time.time() - shown > 0.5:
                shown = time.time()
                show(done, size, started, 0)
    show(done, size, started, 0)
    print()
    return out_path, digest.hexdigest()


def needed(strategy, tables):
    return tables[strategy["tables"]] + [strategy["file"]]


def main():
    parser = argparse.ArgumentParser(description="Downloads a trained strategy and its card tables, and checks them.")
    parser.add_argument("strategy", nargs="*", help="one or more names from the list")
    parser.add_argument("--check", action="store_true", help="check the files that are here against weights.json")
    parser.add_argument("--from", dest="source", help="download from this address instead of the one in weights.json")
    options = parser.parse_args()
    listing = json.loads((ROOT / "weights.json").read_text())
    strategies, tables = listing["strategies"], listing["tables"]

    if options.check:
        bad = 0
        files = {f["path"]: f for s in strategies.values() for f in needed(s, tables)}
        for path, file in files.items():
            if (ROOT / path).exists():
                good = checksum(ROOT / path) == file["sha256"]
                bad += not good
                print(f"{'ok ' if good else 'BAD'}  {path}")
        sys.exit(1 if bad else 0)

    if not options.strategy:
        print(f"{'strategy':<15} {'players':>7} {'stack':>7} {'download':>10}")
        for name, s in strategies.items():
            here = "  here" if all((ROOT / f["path"]).exists() for f in needed(s, tables)) else ""
            print(f"{name:<15} {s['players']:>7} {str(s['big_blinds']) + ' bb':>7} {s['gigabytes'] or '?':>7} GB{here}")
        print("\npython3 scripts/download.py NAME gets one, with the card tables it needs.")
        return

    unknown = [name for name in options.strategy if name not in strategies]
    if unknown:
        sys.exit(f"no strategy named {', '.join(unknown)}; run this with no name to see the list")
    source = (options.source or listing["source"] or "").rstrip("/")
    if not source:
        sys.exit("The trained strategies are not uploaded yet.")
    wanted = {f["path"]: f for name in options.strategy for f in needed(strategies[name], tables)}
    missing = [f for path, f in wanted.items() if not (ROOT / path).exists()]
    if any(not part["bytes"] or not part["sha256"] for f in missing for part in (f, f.get("packed", f))):
        sys.exit("weights.json has no size and checksum for this strategy yet.")

    def left(file):
        part = ROOT / (file["path"] + ".part")
        size = file["bytes"] + (file["packed"]["bytes"] if "packed" in file else 0)
        return size - (part.stat().st_size if part.exists() else 0)

    room, need = shutil.disk_usage(ROOT).free, sum(left(f) for f in missing)
    if need > room:
        sys.exit(f"This needs {need / 1e9:.1f} GB of disk and {room / 1e9:.1f} GB is free.")
    for path in wanted:
        if (ROOT / path).exists():
            print(f"{path}: already here")
    for file in missing:
        print(file["path"])
        sent = file.get("packed", file)
        part = fetch(f"{source}/{sent['path']}", ROOT / file["path"], sent["bytes"])
        print("  checking...", end="", flush=True)
        if checksum(part) != sent["sha256"]:
            part.unlink()
            sys.exit(" the checksum is wrong, so the file was deleted. Please run this again.")
        print(" ok")
        if sent is not file:
            unpacked, digest = unpack(part, ROOT / file["path"], file["bytes"])
            if digest != file["sha256"]:
                unpacked.unlink()
                sys.exit("  the unpacked file is not the one in weights.json, so it was deleted.")
            part.unlink()
            part = unpacked
        os.replace(part, ROOT / file["path"])


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\nStopped. Run the same command again to go on where it was.")
