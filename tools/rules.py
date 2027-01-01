#!/usr/bin/env python3
"""What the compiler cannot tell: that each text has its translation, that some things are written in one place only, and that versions written in several are the same."""
import pathlib
import re
import sys

STR = r'"((?:[^"\\]|\\.)*)"'
# What is written in one place only: (what, where it may be).
ONCE = [
    (re.compile(r'"[^"\n]*https?://[^"\n]*deezer\.com'), "deezer/"),
    (re.compile(r'"(?:mix|album|artist|playlist|channel):'), "store/settings.blood"),
    (re.compile(r'ui\.key\("root"\)'), "app/ids.blood"),
    (re.compile(r'"channels/explore"'), "model/model.blood"),
    (re.compile(r'"[^"\n]* kb/s'), "app/on_settings.blood"),
    # `State.loved` answers; the other files of `app` and `player` put it in what goes to disk.
    (re.compile(r'\.loved\b(?!\()|\bloved: '), ("app/hearts.blood", "app/kept.blood", "player/queue.blood", "model/model.blood", "store/", "deezer/")),
]
# The logic of the window, from the bottom up: each uses only what is before it, and nothing directly in app/ uses app/draw/.
LAYERS = ["app/look.blood", "app/state.blood", "app/msg.blood", "app/menus.blood", "app/on.blood"]
# What `on` hands over to a file of its own, app/on_*.blood, is at its level.
def level(name):
    return "app/on.blood" if name.startswith("app/on_") else name


# What may be used from above all the same, and why.
LET = {
    ("app/threads.blood", "window_loop"): "it starts the threads and then the window, which is what they are beside",
}
# A save that failed is told, never dropped.
DROPPED = re.compile(r"let _ =\s*(?:store\.save_\w+\(|[^;\n]*\.settings\(\)\.save\()")
# These are the same in Spanish.
SAME = {"Color: {}", "Playlists", "Podcasts", "Radios", "{} fans"}
# How a text for the person is written; the code builds the rest from these too.
TOLD = re.compile(r'(?:\btr\(|\bfill\(|\bs\.say\(|\bkeep_queue\(|\.Done\(|\bwhy: )(?:if [^{}"]*\{ )?' + STR + r'(?: \} else \{ ' + STR + r')?')

DEFINED = re.compile(r"^(?:pub |priv )?(?:linear )?(?:const|fn|struct|enum) (?:(\w+)\.)?(\w+)", re.M)


def bare(text):
    """The code without comments and strings, whose `${…}` is code too. The lines stay where they were."""
    out, inside, at = [], ["{"], 0
    while at < len(text):
        said = inside[-1] == '"'
        m = re.compile(r'\\.|\$\{|"|[^"\\$]+|.' if said else r"//.*|'(?:\\.|[^'\\\n])'|[\"{}]|[^/'\"{}]+|.", re.S if said else 0).match(text, at)
        at, tok = m.end(), m[0]
        if said and tok == "${" or not said and tok in ("{", '"'):
            inside.append(tok[-1])
        elif tok == ('"' if said else "}"):
            inside.pop()
        keep = not said and tok[0] not in "'\"" and not tok.startswith("//")
        out.append(tok if keep else " " + "\n" * tok.count("\n"))
    return "".join(out)


def unnamed(text):
    """The same without the names of the variants that each enum declares, which may be those of types."""
    def body(m):
        out, deep = "", 0
        for part in re.split(r"([{}(),\n])", m[2]):
            out += re.sub(r"\w+", "_", part, count=1) if deep == 0 else part
            deep += (part in ("{", "(")) - (part in ("}", ")"))
        return m[1] + out
    return re.sub(r"^((?:pub |priv )?enum \w+ \{)([^\n]+(?=\}$)|\n.*?(?=^\}))", body, text, flags=re.M | re.S)


def uses(text, of, name):
    """Where `text` uses a top-level `name`, or the method `of`.`name`."""
    if of == "State":
        # By what is a State there: `add` or `start` are also of other things.
        who = {"State", *re.findall(r"(\w+): (?:\w+\.)?State\b", text)}
        return re.search(r"\b(?:" + "|".join(sorted(who)) + r")\." + name + r"\(", text)
    if of:
        return re.search(r"\." + name + r"\(", text)
    if name[0].isupper():
        return re.search(r"(?<![\w.])" + name + r"\b", text)
    # What is given a name there, to be called, is not the one of the top level.
    if re.search(r"\b" + name + r": (?:fn)?\(|\blet " + name + r" = \{", text):
        return None
    return re.search(r"(?<![\w.])" + name + r"\(", text)

# Versions written in several places: (of what, {file: how it is written there}).
VERSIONS = [
    ("Blood", {"workspace.blood": r'toolchain: "([^"]+)"', ".github/workflows/build.yml": r"^  BLOOD: (\S+)", "README.md": r"need Blood (\d[\d.]*\d)"}),
    ("wgpu-native", {"tools/setup.sh": r"/wgpu-native/releases/download/v([\d.]+)/", "tools/package.sh": r"/wgpu-native/v([\d.]+)"}),
]

root = pathlib.Path(__file__).resolve().parent.parent
bad = []
code = {}
for p in sorted(root.glob("*/**/*.blood")):
    name = p.relative_to(root).as_posix()
    if name.startswith("out/") or name.endswith("_tests.blood"):
        continue
    code[name] = re.sub(r"^[ \t]*//.*$", "", p.read_text(), flags=re.M)

es = code.pop("model/es.blood")
known = re.findall(r"^\s*" + STR + r"(?= =>| \|)|(?<=\| )" + STR, es, re.M)
known = {a or b for a, b in known}
whole = "\n".join(code.values())
# What `net` says is a detail of a system's error, left as it comes, and what the updater says only goes to the log.
said = "\n".join(text for name, text in code.items() if not name.startswith(("net/", "app/update.blood")))
told = {t for m in TOLD.finditer(said) for t in m.groups() if t and re.search("[a-z]{2}", t) and "$" not in t}
bad += [f"without a translation: {t!r}" for t in sorted(told - known - SAME)]
literals = set(re.findall(STR, whole))
bad += [f"translated, and nothing says it: {t!r}" for t in sorted(known - literals - told)]

for name, text in code.items():
    for what, where in ONCE:
        if name.startswith(where):
            continue
        for m in what.finditer(text):
            bad.append(f"{name}:{text.count(chr(10), 0, m.start()) + 1}: {m.group()!r} belongs in {where}")
    for m in DROPPED.finditer(text):
        bad.append(f"{name}:{text.count(chr(10), 0, m.start()) + 1}: {m.group()!r} drops whether it was saved")

logic = {name: unnamed(bare(text)) for name, text in code.items()}
where = {name: DEFINED.findall(text) for name, text in logic.items()}
for name, text in logic.items():
    if name.count("/") > 1 or not name.startswith("app/"):
        continue
    above = {n for n in where if n.startswith("app/draw/")}
    if level(name) in LAYERS:
        above |= {n for n in where if level(n) in LAYERS[LAYERS.index(level(name)) + 1:]}
    below = {d[1] for n, all_of in where.items() if n not in above for d in all_of}
    for high in sorted(above):
        for of, what in where[high]:
            if (name, what) in LET or of and of != "State" and what in below:
                continue
            m = uses(text, of, what)
            if m:
                bad.append(f"{name}:{text.count(chr(10), 0, m.start()) + 1}: uses {of + '.' if of else ''}{what} of {high}, which is above it")

for what, places in VERSIONS:
    found = {name: re.findall(how, (root / name).read_text(), re.M) for name, how in places.items()}
    if not all(found.values()) or len({v for all_ in found.values() for v in all_}) != 1:
        bad.append(f"not one version of {what}: " + ", ".join(f"{name} has {' and '.join(v) or 'none'}" for name, v in found.items()))

print("\n".join(bad) or "rules: ok")
sys.exit(bool(bad))
