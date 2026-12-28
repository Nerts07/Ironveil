"""Writes one HLSL file for each shader of tests/shaders, with only what that shader uses. Usage: slice.py SOURCE.hlsl OUT_FOLDER

compute.hlsl has shaders that need shader model 6, and Wine's compiler stops at the first thing in a file that it does not
know. The code itself is copied as it is. Prints the names of the shaders.
"""
import pathlib
import re
import sys

source, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
text = re.sub(r"//[^\n]*", "", source.read_text())

# Cut the file into its declarations: up to a ; or a closing } outside of all brackets.
pieces, macros, depth, start, i = [], [], 0, 0, 0
while i < len(text):
    c = text[i]
    if c == "#" and depth == 0 and not text[start:i].strip():
        end = i
        while True:
            end = text.find("\n", end + 1)
            if end < 0 or text[end - 1] != "\\":
                break
        macros.append(text[i : end if end > 0 else len(text)])
        i = start = end if end > 0 else len(text)
        continue
    depth += c in "{(["
    depth -= c in "})]"
    if depth == 0 and (c == ";" or (c == "}" and not re.match(r"\s*;", text[i + 1 :]))):
        pieces.append(text[start : i + 1].strip())
        start = i + 1
    i += 1

words = lambda piece: set(re.findall(r"[A-Za-z_]\w*", piece))
defined = {}
for number, piece in enumerate(pieces):
    head = re.sub(r"\[[^\]]*\]\s*(?=[\[A-Za-z])", "", piece, count=3) if piece.startswith("[") else piece
    match = re.match(r"cbuffer\s+(\w+)", head)
    if match:
        body = head[head.index("{") :]
        names = re.findall(r"(\w+)\s*(?:\[[^\]]*\])?\s*[,;]", body) + [match.group(1)]
    elif re.match(r"struct\s+(\w+)", head):
        names = [re.match(r"struct\s+(\w+)", head).group(1)]
    else:
        match = re.match(r"(?:static\s+|const\s+|groupshared\s+|globallycoherent\s+)*[A-Za-z_]\w*(?:<[^>]*>)?\s+(\w+)", head)
        names = [match.group(1)] if match else []
    for name in names:
        defined.setdefault(name, []).append(number)

macro_names = {re.match(r"#define\s+(\w+)", m).group(1): m for m in macros if m.startswith("#define")}
for name in [n for n in defined if re.search(r"_(cs|vs|ps|gs)$", n)]:
    needed, todo, used_macros = set(), [name], []
    while todo:
        word = todo.pop()
        if word in macro_names and macro_names[word] not in used_macros:
            used_macros.append(macro_names[word])
            todo += words(macro_names[word])
        for number in defined.get(word, []):
            if number not in needed:
                needed.add(number)
                todo += words(pieces[number])
    (out / f"{source.stem}.{name}.hlsl").write_text("\n".join(used_macros + [pieces[n] for n in sorted(needed)]) + "\n")
    print(name)
