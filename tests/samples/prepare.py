"""Prepares the build of Microsoft's samples. Usage: prepare.py SAMPLES OUR_HEADERS HEADERS_OUT BIN COMMANDS

Writes two things, and changes nothing in the samples:
 - d3d12.h for GCC. Functions that return a small struct work differently in GCC and Microsoft's compiler. Microsoft's
   header has a second form for GCC, where the caller passes the place of the result. This adds the usual form on top.
 - The commands that compile the shaders. They are taken from Microsoft's own project files, word for word, apart from
   the paths.
"""
import pathlib
import re
import shutil
import sys

samples, ours, headers, out, commands = map(pathlib.Path, sys.argv[1:6])


def header() -> None:
    text = (ours / "directx/d3d12.h").read_text()
    form = re.compile(r"#else\n(\s*)virtual (\w+) \*STDMETHODCALLTYPE (\w+)\(\s*(.*?)\) = 0;\n#endif", re.S)

    def add(match: re.Match) -> str:
        indent, kind, name, parameters = match.groups()
        rest = [p.strip() for p in parameters.split(",")][1:]  # the first one is the place of the result
        names = [re.sub(r"_\w+_(\(.*?\))?\s*", "", p).split()[-1].lstrip("*") for p in rest]
        plain = ", ".join(rest)
        call = ", ".join(["&result"] + names)
        return match.group(0)[: -len("#endif")] + f"{indent}{kind} {name}({plain}) {{ {kind} result; return *{name}({call}); }}\n#endif"

    text, count = form.subn(add, text)
    if count < 20:
        sys.exit(f"only {count} functions found in d3d12.h, the header has changed")
    (headers / "directx").mkdir(parents=True, exist_ok=True)
    for other in (ours / "directx").glob("*.h"):
        shutil.copy(other, headers / "directx" / other.name)
    (headers / "directx/d3d12.h").write_text(text)
    (headers / "d3d12.h").write_text("#pragma once\n#include \"directx/d3d12.h\"\n#include <dxguids/dxguids.h>\n")


def windows(path: pathlib.Path) -> str:
    return "G:\\" + str(path.resolve().relative_to(pathlib.Path.cwd())).replace("/", "\\")


def shaders() -> None:
    lines = []
    for project in sorted(samples.glob("**/*.vcxproj")):
        name, folder = project.stem, project.parent
        target = out / name
        target.mkdir(parents=True, exist_ok=True)
        text = project.read_text(encoding="utf-8-sig")
        for source, body in re.findall(r'<CustomBuild Include="([^"]+\.hlsl)">(.*?)</CustomBuild>', text, re.S):
            command = re.search(r"<Command[^>]*>([^<]*)</Command>", body)
            for line in (command.group(1) if command else "").replace("&quot;", '"').splitlines():
                if not line.strip():
                    continue
                line = line.replace("$(OutDir)", windows(target) + "\\").replace("%(Filename)", pathlib.PurePath(source).stem).replace("%(FullPath)", windows(folder / source))
                lines.append(re.sub(r"^\S*dxc\.exe", lambda _: windows(pathlib.Path("build/tools/dxc/bin/x64/dxc.exe")), line.strip()))
        for source, body in re.findall(r'<FxCompile Include="([^"]+)">(.*?)</FxCompile>', text, re.S):
            def setting(tag: str, default: str = "") -> str:
                found = re.search(rf"<{tag} Condition=\"[^\"]*Release\|x64[^\"]*\">([^<]*)</{tag}>", body)
                return found.group(1).strip() if found and found.group(1).strip() else default
            stage = {"Vertex": "vs", "Pixel": "ps", "Compute": "cs"}[setting("ShaderType")]
            stem = pathlib.PurePath(source).stem
            lines.append(f'{windows(pathlib.Path("build/tools/dxc/bin/x64/dxc.exe"))} -nologo -T{stage}_{setting("ShaderModel").replace(".", "_")} -E{setting("EntryPointName", "main")} '
                         f'-Qembed_debug -Zi -Fh {windows(target / (source + ".h"))} -Vn g_{stem} {windows(folder / source)}')
    commands.write_text("\n".join(lines) + "\n")
    print(f"{len(lines)} shaders")


header()
shaders()
