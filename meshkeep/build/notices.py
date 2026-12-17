#!/usr/bin/env python3
"""Third-party licence texts for a firmware release.

  notices.py collect <env> <outfile> <framework>
      Gather the licence, copying and notice files of the PlatformIO libraries
      and framework packages used by an env; <framework> selects the framework package, for example
      arduinoespressif32 or arduinoadafruitnrf52 (after it has been built).
  notices.py merge <outfile> <input>...
      Merge collected files, listing each distinct text once with every
      component that carries it.
"""
import hashlib
import os
import re
import sys

NAME = re.compile(r"^(licen[sc]e|copying|notice|copyright)([-_.].*)?$", re.I)
SKIP = re.compile(r"(^|/)(examples?|tests?|docs?|\.git)(/|$)", re.I)
MARK = "@@@ "


def roots(env, framework):
    home = os.path.expanduser(os.environ.get("PLATFORMIO_CORE_DIR", "~/.platformio"))
    out = []
    libdeps = os.path.join(".pio", "libdeps", env)
    if os.path.isdir(libdeps):
        out += [os.path.join(libdeps, d) for d in sorted(os.listdir(libdeps))]
    pk = os.path.join(home, "packages")
    if os.path.isdir(pk):
        out += [os.path.join(pk, d) for d in sorted(os.listdir(pk)) if d.startswith("framework-") and framework in d]
    return out


def collect(env, outfile, framework):
    blocks = []
    for root in roots(env, framework):
        comp = os.path.basename(root)
        for dp, dn, fn in os.walk(root):
            rel = os.path.relpath(dp, root)
            if rel.count(os.sep) >= 6 or SKIP.search(rel):
                dn[:] = []
                continue
            for f in sorted(fn):
                if NAME.match(os.path.splitext(f)[0]) or NAME.match(f):
                    p = os.path.join(dp, f)
                    try:
                        text = open(p, encoding="utf-8", errors="replace").read().strip()
                    except OSError:
                        continue
                    if text:
                        blocks.append((comp + "/" + os.path.relpath(p, root), text))
    with open(outfile, "w", encoding="utf-8") as o:
        for name, text in blocks:
            o.write(MARK + name + "\n" + text + "\n" + MARK + "end\n")
    print("collected %d licence files for %s" % (len(blocks), env))


def parse(path):
    name = None
    buf = []
    for line in open(path, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if line.startswith(MARK):
            if line == MARK + "end":
                yield name, "\n".join(buf)
                name, buf = None, []
            else:
                name = line[len(MARK):]
        elif name is not None:
            buf.append(line)


def merge(outfile, inputs):
    texts = {}
    for p in inputs:
        for name, text in parse(p):
            key = hashlib.sha256(re.sub(r"\s+", " ", text).encode()).hexdigest()
            entry = texts.setdefault(key, (text, []))
            if name not in entry[1]:
                entry[1].append(name)
    with open(outfile, "w", encoding="utf-8") as o:
        o.write("Third-party licences in the firmware images\n"
                "===========================================\n\n"
                "Libraries and framework packages built into the images. Each distinct\n"
                "text appears once, with every file that carries it.\n\n")
        for text, names in sorted(texts.values(), key=lambda e: e[1][0]):
            o.write("-" * 78 + "\n")
            for n in sorted(names):
                o.write(n + "\n")
            o.write("\n" + text + "\n\n")
    print("merged %d distinct licence texts" % len(texts))


if __name__ == "__main__":
    if len(sys.argv) >= 4 and sys.argv[1] == "collect":
        collect(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else "framework")
    elif len(sys.argv) >= 4 and sys.argv[1] == "merge":
        merge(sys.argv[2], sys.argv[3:])
    else:
        sys.exit(__doc__)
