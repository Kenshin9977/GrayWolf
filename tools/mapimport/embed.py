# Embeds the Blender import scripts' bodies into the exe as raw string literals under MSVC's 16 KB
# limit: map_import.py into src/GrayWolf/GrayWolf/MapImportScript.cpp, model_import.py into
# ModelImportScript.cpp, each with materials.py (the materials built from the .materials.json
# sidecar, shared by both) in place of its "# ---- materials.py" line.
# Run after editing any of them: python tools/mapimport/embed.py
# --check writes nothing: exit 1 when a .cpp is not what embedding would write (line endings aside).
# --check --staged compares the files as staged in git, not as in the work tree (the pre-commit hook).
import argparse
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SCRIPTS = "tools/mapimport/"
CPP = "src/GrayWolf/GrayWolf/"
MARK = "// ---- the script body"
TARGETS = (("map_import.py", "MapImportScript.cpp"), ("model_import.py", "ModelImportScript.cpp"))


def read(path, staged):
    """A repository file's text, its line endings as \\n."""
    if staged:
        got = subprocess.run(["git", "-C", ROOT, "show", ":" + path], capture_output=True)
        if got.returncode != 0:
            raise SystemExit("%s: not in git's index: %s" % (path, got.stderr.decode("utf-8", "replace").strip()))
        data = got.stdout
    else:
        with open(os.path.join(ROOT, path), "rb") as f:
            data = f.read()
    return data.decode("utf-8").replace("\r\n", "\n")


def embedded(script, cpp, staged):
    """The .cpp with the script's body embedded, the .cpp as it is, and a line on the body."""
    body = read(SCRIPTS + script, staged)
    # the part a script runs on its own (its parameters, for testing) stays out
    body = body.split("# ---- body\n", 1)[1]
    if "# ---- materials.py\n" not in body:
        raise SystemExit("%s has no '# ---- materials.py' line" % script)
    body = body.replace("# ---- materials.py\n", read(SCRIPTS + "materials.py", staged), 1)
    if ("/" + "*") in body or (")PY" + '"') in body:
        raise SystemExit("%s holds a sequence a C++ raw literal or the repo hook refuses" % script)
    chunks, cur = [], ""
    for line in body.splitlines(keepends=True):
        if len(cur) + len(line) > 12000:
            chunks.append(cur)
            cur = ""
        cur += line
    chunks.append(cur)
    now = read(CPP + cpp, staged)
    lits = "\n".join('R"PY(' + c + ')PY"' for c in chunks)
    text = (now.split(MARK)[0] + MARK + " (tools/mapimport/%s, embedded by embed.py: edit it there)\n"
            "const char* const Body =\n" % script + lits + ";\n}\n}\n")
    return text, now, "%d bytes in %d literals" % (len(body), len(chunks))


def first_difference(want, now):
    a, b = want.split("\n"), now.split("\n")
    n = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
    line = lambda t: repr(t[n][:120]) if n < len(t) else "(the file ends)"
    return "line %d: the .cpp has %s, the scripts give %s" % (n + 1, line(b), line(a))


def main():
    p = argparse.ArgumentParser(description="Embeds the Blender import scripts into the exe's sources.")
    p.add_argument("--check", action="store_true", help="write nothing; exit 1 when a .cpp does not match its scripts")
    p.add_argument("--staged", action="store_true", help="with --check: compare the files as staged in git")
    args = p.parse_args()
    if args.staged and not args.check:
        p.error("--staged goes with --check")
    stale = 0
    for script, cpp in TARGETS:
        text, now, size = embedded(script, cpp, args.staged)
        if not args.check:
            with open(os.path.join(ROOT, CPP + cpp), "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            print("%s -> %s" % (size, os.path.normpath(os.path.join(ROOT, CPP + cpp))))
        elif text != now:
            stale += 1
            print("%s%s does not match tools/mapimport/%s and materials.py%s\n  %s" % (
                CPP, cpp, script, " (as staged)" if args.staged else "", first_difference(text, now)))
    if stale:
        raise SystemExit("edit the scripts in tools/mapimport, run python tools/mapimport/embed.py, "
                         "and commit the .cpp files with them")
    if args.check:
        print("the embedded import scripts match tools/mapimport")


if __name__ == "__main__":
    main()
