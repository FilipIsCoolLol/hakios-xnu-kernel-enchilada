#!/usr/bin/env python3
"""Generate typed OpenGLES interposers from Khronos XML and Apple SDK exports."""
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

xml, apple, mesa = map(Path, sys.argv[1:])
root = ET.parse(xml).getroot()
public = set(re.findall(r"\b_gl\w+", apple.read_text()))
exports = set(mesa.read_text().split())
names = {
    c.get("name")
    for f in root.findall("feature") if f.get("api") == "gles2" and f.get("number") in ("2.0", "3.0")
    for c in f.findall("require/command")
}
entries = []
for command in root.findall("commands/command"):
    proto = command.find("proto")
    name = None if proto is None else proto.findtext("name")
    if name not in names or "_" + name not in public or name not in exports:
        continue
    ret = "".join(proto.itertext()).rsplit(name, 1)[0].strip()
    params = ", ".join("".join(p.itertext()) for p in command.findall("param")) or "void"
    args = ", ".join(p.findtext("name") for p in command.findall("param"))
    prefix = "return " if ret != "void" else ""
    print(f"static {ret} (*mesa_{name})({params});")
    print(f"static {ret} app_{name}({params}) {{")
    print(f"    {prefix}(app_current ? mesa_{name} : {name})({args});")
    print("}")
    print(f"INTERPOSE(app_{name}, {name});")
    entries.append(name)

assert {"glCreateShader", "glBindVertexArray", "glReadPixels", "glGetString"} <= set(entries)
print("static bool load_gl(void *mesa) {")
for name in entries:
    print(f'    if (!(mesa_{name} = dlsym(mesa, "{name}"))) return false;')
print("    return true;\n}")
print("static void *app_proc(const char *name) {")
for name in entries:
    print(f'    if (!strcmp(name, "{name}")) return (void *)app_{name};')
print("    return NULL;\n}")
