#!/usr/bin/python3 -I
"""Speaks like DepotDownloader 3.4.0, without Steam. FAKE names what goes wrong: refuse, damage, escape, shared or foreign."""
import hashlib
import os
import pathlib
import re
import sys
import time

words = sys.argv[1:]
value = lambda name: words[words.index(name) + 1]
home, folder = pathlib.Path(os.environ["CFFIXED_USER_HOME"]), pathlib.Path(value("-dir"))
fake = pathlib.Path(__file__).with_suffix(".mode").read_text().split() if pathlib.Path(__file__).with_suffix(".mode").exists() else []
say = lambda text: print(text, flush=True)
FILES = {"Game.exe": b"program" * 9000, "data\\big.pak": bytes(range(256)) * 2000, "steam_api.dll": b"steam", "empty.txt": b""}
token = home / "token"

say("Connecting to Steam3... Done!")
if "-qr" in words:
    say("Logging in with QR code...")
    for text in ("", "\nThe QR code has changed:\n"):  # the real tool draws a new code every 20 seconds
        say(text + "Use the Steam Mobile App to sign in with this QR code:")
        for y in range(37):
            say("".join("██" if 4 <= x < 33 and 4 <= y < 33 and (x * y) % 3 == 0 else "  " for x in range(37)))
    token.write_text("secret")
    say("Success! Next time you can login with -username SecretName -remember-password instead of -qr.")
elif value("-username") != "SecretName" or not token.exists():
    sys.exit("Failed to authenticate with Steam: no sign-in")
elif "refuse" in fake and not (home / "refused").exists():
    (home / "refused").write_text("")
    say("Logging 'SecretName' into Steam3... Unable to login to Steam3: AccessDenied")
    sys.exit(1)
if "foreign" in fake:
    say(f"App {value('-app')} (A Game) is not available from this account.")
    sys.exit(1)
if value("-osarch") == "64":
    if "shared" not in fake:
        say(f"Couldn't find any depots to download for app {value('-app')}")
        sys.exit(1)
    del FILES["Game.exe"]
folder.mkdir(parents=True, exist_ok=True)
if "-manifest-only" in words:
    rows = [f"{len(data):>14} {1:>6} {hashlib.sha1(data).hexdigest()} {256 if name == 'Game.exe' else 0:>5X} {name}" for name, data in FILES.items()]
    rows.append(f"{0:>14} {0:>6} {'0' * 40} {64:>5X} data")  # flags are hexadecimal: 40 is a folder
    if "escape" in fake:
        rows.append(f"{1:>14} {1:>6} {'1' * 40} {0:>5} ..\\..\\outside.txt")
    total = sum(map(len, FILES.values()))
    (folder / "manifest_8_1.txt").write_text(f"Total bytes on disk    : {total // 10} \nTotal bytes compressed : 9 \n")
    (folder / "manifest_9_1.txt").write_text(
        f"Content Manifest for Depot 9 \n\nTotal bytes on disk    : {total} \nTotal bytes compressed : {total // 2} \n\n\n"
        "          Size Chunks File SHA                                 Flags Name\n" + "\n".join(rows) + "\n")
    sys.exit(0)
# A shared package comes first. The tool counts it from 0 to 100 by itself.
say("Processing depot 8\nProcessing depot 9\nDownloading depot 8")
say(" 50.00% a\n100.00% b\nDepot 8 - Downloaded 1 bytes (1 bytes uncompressed)\nDownloading depot 9")
for number, (name, data) in enumerate(FILES.items(), 1):
    path = folder / name.replace("\\", "/")
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists():
        path.write_bytes(b"x" * len(data) if "damage" in fake and name.startswith("data") else data)
        with open(home.parent / "written.txt", "a") as log:
            log.write(name + "\n")
    say(f" {number * 100 / len(FILES):05.2f}% {path}")
    time.sleep(0.15)
say("Total downloaded: 1 bytes (1 bytes uncompressed) from 1 depots")
