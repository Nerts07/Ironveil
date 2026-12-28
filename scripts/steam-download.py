#!/usr/bin/python3 -I
"""Downloads the Windows version of a Steam game that you own, with DepotDownloader. Milestone B4.

You sign in by scanning a QR code with the Steam app on your phone. No password is ever typed. The tool keeps the sign-in
in a private folder, which this script deletes at the end, whatever happens. Your account name is never shown or logged.

usage: scripts/steam-download.py [link of the store page or number of the game] [folder]
       --size-only   shows what would be downloaded, and stops
       --pause       stops the download once in the middle and continues it, to test that
"""
import hashlib
import json
import os
import pathlib
import random
import re
import shutil
import signal
import struct
import subprocess
import sys
import urllib.request
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent / "build/steam"
TOOL = pathlib.Path(os.environ.get("STEAM_TOOL", ROOT / "tool/DepotDownloader"))
PRIVATE = ROOT / "signin"


class Problem(Exception):
    pass


def read_code(lines):
    """Turns the tool's drawing into rows of true (dark) and false. Two characters are one dot."""
    first = next(lines).rstrip("\n")
    size = len(first) // 2
    if size < 21 or first.strip("█ "):  # the smallest QR code has 21 dots
        raise Problem("The drawing of the QR code was not understood.")
    rows = [first] + [next(lines).rstrip("\n") for _ in range(size - 1)]
    return [[row[2 * x:2 * x + 1] == "█" for x in range(size)] for row in rows]


def draw_code(code):
    """Dark on white, whatever colours the terminal has. Each line of text shows two rows of dots."""
    colour = {True: 16, False: 231}
    print()
    for y in range(0, len(code), 2):
        below = code[y + 1] if y + 1 < len(code) else [False] * len(code)
        print("   " + "".join(f"\x1b[38;5;{colour[top]};48;5;{colour[low]}m▀" for top, low in zip(code[y], below)) + "\x1b[0m")
    # The same as a picture, for terminals that leave gaps between their lines.
    scale = 12
    rows = b"".join((b"\0" + b"".join((b"\0" if dot else b"\xff") * scale for dot in row)) * scale for row in code)
    side = len(code) * scale
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    picture = PRIVATE / "code.png"
    picture.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 0, 0, 0, 0)) +
                        chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
    print("\nOpen the Steam app on your phone, tap the shield at the bottom, then scan this code.")
    print(f'If it does not scan, open it as a picture in a second terminal: open "{picture}"\n', flush=True)


class Tool:
    """Runs DepotDownloader. It signs in with the code once, and uses the kept sign-in after that."""

    def __init__(self, game, folder, anonymous=False):
        self.game, self.folder, self.anonymous = game, folder, anonymous
        self.account = None
        self.process = None
        self.sizes = {}  # bytes of each depot, which is one package of a game. Filled from the manifests.

    def run(self, *options, stop_at=None):
        if self.anonymous or not self.account:
            return self._run(options, [] if self.anonymous else ["-qr", "-remember-password"], stop_at)
        try:
            return self._run(options, ["-username", self.account, "-remember-password"], stop_at)
        except Problem as problem:
            if "sign-in" not in str(problem):
                raise
            print("Steam did not accept the kept sign-in, so it needs one more scan.")
            return self._run(options, ["-qr", "-remember-password"], stop_at)

    def _run(self, options, sign_in, stop_at):
        # The tool finds its settings folder through CFFIXED_USER_HOME. With HOME alone, they would go to the real one.
        environment = {"HOME": str(PRIVATE), "CFFIXED_USER_HOME": str(PRIVATE), "PATH": "/usr/bin:/bin", "LANG": "en_US.UTF-8",
                       "TMPDIR": os.environ.get("TMPDIR", "/tmp")}
        # A login number of its own, because Steam disconnects two programs that share one, such as your Steam app.
        words = [str(TOOL), "-app", self.game, "-os", "windows", "-dir", str(self.folder), "-loginid",
                 str(random.randrange(10_000, 2**31)), *sign_in, *options]
        self.process = subprocess.Popen(words, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
        seen, shown, finished, depot = [], -1, 0, None
        lines = iter(self.process.stdout)
        for line in lines:
            # Steam sends a new code about every 20 seconds. The tool writes this line before each of them.
            if "with this QR code" in line:
                draw_code(read_code(lines))
                continue
            if name := re.search(r"login with -username (\S+) ", line):
                self.account = name[1]
                print("Signed in.", flush=True)
            if start := re.match(r"Downloading depot (\d+)\s*$", line):
                finished += self.sizes.get(depot, 0)
                depot = start[1]
            if part := re.match(r"\s*([\d.,]+)% ", line):
                # The tool counts every depot from 0 to 100, so put them together by their sizes.
                share = float(part[1].replace(",", ".")) / 100
                total = sum(self.sizes.values())
                percent = int(100 * (finished + share * self.sizes.get(depot, 0)) / total if total else 100 * share)
                if percent > shown:
                    shown = percent
                    print(f"\rDownloading: {percent}%  ", end="", flush=True)
                if stop_at and percent >= stop_at:
                    self.end()
                    print()
                    return seen
                continue
            seen.append(line.rstrip())
        status = self.process.wait()
        if shown >= 0:
            print()
        text = "\n".join(seen)
        if "is not available from this account" in text:
            raise Problem("This Steam account does not own the game, or the game has no Windows version for it.")
        if re.search(r"Failed to authenticate|Unable to login|AccessDenied|InvalidPassword|Login failed", text):
            raise Problem("Steam refused the sign-in.")
        if "find any depots" in text:
            return seen  # nothing for these systems, which is an answer and no error
        if status != 0:
            last = [line.replace(self.account or "\0", "(your account)") for line in seen if "█" not in line][-4:]
            raise Problem(f"DepotDownloader ended with status {status}:\n  " + "\n  ".join(last))
        return seen

    def end(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(10)
            except subprocess.TimeoutExpired:
                self.process.kill()


def store_entry(game):
    """Name and systems of a game from Steam's public store, which gets only the number."""
    address = f"https://store.steampowered.com/api/appdetails?appids={game}&filters=basic,platforms"
    try:
        with urllib.request.urlopen(address, timeout=15) as answer:
            entry = json.load(answer)[game]
        return entry["data"] if entry.get("success") else None
    except (OSError, ValueError, KeyError, TypeError):
        return None


def read_manifests(folder):
    """The files that Steam says belong to the game: path, size and SHA-1, or None for a folder."""
    files, compressed, sizes = {}, 0, {}
    for manifest in folder.glob("manifest_*.txt"):
        text = manifest.read_text(encoding="utf-8", errors="replace")
        compressed += int(re.search(r"Total bytes compressed\s*:\s*(\d+)", text)[1])
        sizes[manifest.name.split("_")[1]] = int(re.search(r"Total bytes on disk\s*:\s*(\d+)", text)[1])
        for size, chunks, sha, flags, name in re.findall(r"^\s*(\d+)\s+(\d+)\s+([0-9a-f]{40})\s+([0-9A-Fa-f]+) (.+)$", text, re.M):
            is_folder = int(flags, 16) & 0x40  # the tool writes them as hexadecimal numbers
            files[name.replace("\\", "/")] = None if is_folder else (int(size), sha)
    return files, compressed, sizes


def check_files(folder, files):
    """Compares every file with Steam's own list, without the tool."""
    bad = []
    for name, expected in files.items():
        path = folder / name
        if not path.resolve().is_relative_to(folder.resolve()):
            raise Problem(f"The list names a file outside of the game's folder: {name}")
        if expected is None:
            if not path.is_dir():
                bad.append(name)
            continue
        size, sha = expected
        if not path.is_file() or path.stat().st_size != size:
            bad.append(name)
        elif size:
            digest = hashlib.sha1()
            with open(path, "rb") as file:
                while part := file.read(1 << 20):
                    digest.update(part)
            if digest.hexdigest() != sha:
                bad.append(name)
    return bad


def human(count):
    return f"{count / 1e9:.1f} GB" if count >= 1e9 else f"{count / 1e6:.0f} MB"


def main():
    options = [word for word in sys.argv[1:] if word.startswith("--")]
    words = [word for word in sys.argv[1:] if not word.startswith("--")]
    if unknown := set(options) - {"--size-only", "--pause", "--anonymous"}:
        raise Problem(f"unknown option {unknown.pop()}\n{__doc__}")
    if not TOOL.is_file():
        raise Problem(f"DepotDownloader is not in {TOOL.parent}. See docs/STATUS.md, B4.")
    word = words[0] if words else input("Paste the link of the game's page in the Steam store, then press Return: ").strip()
    number = re.search(r"/app/(\d+)", word) or re.fullmatch(r"(\d+)", word)
    if not number:
        raise Problem("That is not a link like https://store.steampowered.com/app/620/ or a number.")
    game = number[1]
    entry = store_entry(game)
    if entry:
        print(f"Game: {entry['name']}")
        if not entry.get("platforms", {}).get("windows", True):
            raise Problem("Steam says that this game has no Windows version.")
    else:
        print(f"Game number {game}. The store has no public page for it.")
    folder = pathlib.Path(words[1]).resolve() if len(words) > 1 else ROOT / "games" / game
    lists = folder.parent / f".lists-{game}"

    shutil.rmtree(PRIVATE, ignore_errors=True)
    PRIVATE.mkdir(parents=True, mode=0o700)
    tool = Tool(game, lists, "--anonymous" in options)
    try:
        for bits in ("64", "32"):
            shutil.rmtree(lists, ignore_errors=True)
            tool.run("-osarch", bits, "-manifest-only")
            files, compressed, tool.sizes = read_manifests(lists)
            # Data that both versions share is listed for either one, so only a program proves the version.
            if any(name.lower().endswith(".exe") for name in files):
                break
            print(f"No {bits}-bit Windows version found.")
        else:
            raise Problem("Steam lists no Windows program for this game.")
        needed = sum(entry[0] for entry in files.values() if entry)
        folder.parent.mkdir(parents=True, exist_ok=True)
        free = shutil.disk_usage(folder.parent).free
        count = sum(entry is not None for entry in files.values())
        print(f"{bits}-bit Windows version: {count} files, {human(needed)} on disk, {human(compressed)} to download. "
              f"Free: {human(free)}.")
        if "--size-only" in options:
            return
        if needed + 2e9 > free and not folder.exists():
            raise Problem("That leaves less than 2 GB free on this disk, so nothing was downloaded. Name another folder after the link.")
        tool.folder = folder
        if "--pause" in options:
            tool.run("-osarch", bits, stop_at=30)
            print("Stopped at 30% on purpose. Continuing...")
        tool.run("-osarch", bits)
        print("Checking every file...", flush=True)
        if bad := check_files(folder, files):
            raise Problem(f"{len(bad)} of {count} files are missing or wrong, for example {bad[0]}")
        print(f"PASS all {count} files match Steam's list.")
        print(f"The game is in {folder}")
        if any(pathlib.Path(name).name.lower() in ("steam_api.dll", "steam_api64.dll") for name in files):
            print("It uses Steam's own library, so it may only start while Steam for Windows runs. That is milestone B6.")
        for name in sorted(name for name in files if name.lower().endswith(".exe")):
            print(f"  program: {name}")
    finally:
        tool.end()
        shutil.rmtree(PRIVATE, ignore_errors=True)
        shutil.rmtree(lists, ignore_errors=True)
        print("The sign-in was deleted from this Mac." if not PRIVATE.exists() else f"Delete this folder yourself: {PRIVATE}")


for number in (signal.SIGTERM, signal.SIGHUP):
    signal.signal(number, lambda *_: sys.exit(1))  # so that a closed terminal also deletes the sign-in
try:
    main()
except Problem as problem:
    print(f"\n{problem}")
    sys.exit(1)
except (KeyboardInterrupt, EOFError):
    print("\nStopped. Run the same command again to continue.")
    sys.exit(1)
