"""Is what the site says true? usage: check.py CBELT INCLUDE [CLANG [CBELT.C]]

- cbelt finds each mistake marked in examples/ (`// expect: RULE`), and nothing else
- clang -Wall -Wextra finds none of them, as the site says
- <pre data-from="a.c a.cbelt">: each line stands in one of these files, but for the
  comment after it. In a line marked as wrong that comment is cbelt's message
- <pre data-whole="a.c">: it is all of the file
- a program in examples/ with an a.out prints just that, given a.in, and runs clean with
  the sanitizers
- every link between the pages leads somewhere
- library.html has all of cbelt.h and cbelt_lib.h, and says what is unsafe
"""
import collections, html.parser, pathlib, re, subprocess, sys, tempfile

cbelt, include = str(pathlib.Path(sys.argv[1]).resolve()), sys.argv[2]
clang = sys.argv[3] if len(sys.argv) > 3 else "clang"
library_c = sys.argv[4] if len(sys.argv) > 4 else str(pathlib.Path(include).resolve().parent / "src/cbelt.c")
here = pathlib.Path(__file__).resolve().parent
flags = ["-std=c11", "-I" + str(pathlib.Path(include).resolve())]
problems, said = [], {}


def bare(line):
    return " ".join(line.split("//")[0].split())


for file in sorted((here / "examples").glob("*.c")):
    run = subprocess.run([cbelt, "lint", "--plain", file.name, "--", *flags], cwd=file.parent, capture_output=True, text=True)
    said[file.name] = run.stdout
    got = collections.Counter((int(n), rule) for n, rule in re.findall(r"^[^:]+\.c:(\d+):.*\[([a-z-]+)\]$", run.stdout, re.M))
    lines = file.read_text().splitlines()
    want = collections.Counter((n, rule) for n, line in enumerate(lines, 1) if "expect: " in line
                               for rule in line.split("expect: ")[1].split())
    if got != want or run.returncode not in (0, 1) or re.search(r"\.cbelt:\d", run.stdout):
        problems.append(f"{file.name}: wanted {dict(want - got)}, got {dict(got - want)}\n{run.stdout}{run.stderr}")
    run = subprocess.run([clang, *flags, "-Wno-unused-command-line-argument", "-Wall", "-Wextra", "-fsyntax-only", file.name], cwd=file.parent, capture_output=True, text=True)
    if run.returncode or run.stderr:
        problems.append(f"{file.name}: clang says\n{run.stderr}")


for wanted in sorted((here / "examples").glob("*.out")):
    file, given = wanted.with_suffix(".c"), wanted.with_suffix(".in")
    with tempfile.TemporaryDirectory() as made:
        program = made + "/program"
        run = subprocess.run([clang, *flags, "-Wno-unused-command-line-argument", "-g", "-fsanitize=address,undefined",
                              "-fno-sanitize-recover", "-pthread", str(file), library_c, "-o", program],
                             capture_output=True, text=True)
        if run.returncode:
            problems.append(f"{file.name}: doesn't compile\n{run.stderr}")
            continue
        run = subprocess.run([program], input=given.read_text() if given.exists() else "", capture_output=True, text=True)
        if run.returncode or run.stdout != wanted.read_text():
            problems.append(f"{file.name}: printed\n{run.stdout}{run.stderr}")


class Page(html.parser.HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.open, self.ids, self.links, self.blocks, self.path = [], set(), [], [], path
        self.feed(path.read_text())
        if self.open:
            problems.append(f"{path.name}: never closed: {self.open}")

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        self.ids.add(attrs.get("id"))
        self.links.append(attrs.get("href"))
        if tag not in ("meta", "link", "br", "rect"):
            self.open.append(tag)
        if tag == "pre":
            self.blocks.append([attrs.get("data-from", "").split(), "", attrs.get("data-whole")])
        self.bad = attrs.get("class") == "bad"

    def handle_startendtag(self, tag, attrs):
        pass

    def handle_endtag(self, tag):
        self.bad = False
        if not self.open or self.open.pop() != tag:
            problems.append(f"{self.path.name}:{self.getpos()[0]}: </{tag}> closes something else")

    def handle_data(self, data):
        if "pre" in self.open:
            self.blocks[-1][1] += "".join(line.replace("//", "//!") if self.bad else line for line in data.splitlines(True))


pages = {p.name: Page(p) for p in sorted(here.glob("*.html"))}
shown = 0
for name, page in pages.items():
    for link in filter(None, page.links):
        if re.match(r"https?:", link):
            continue
        to, _, at = link.partition("#")
        to = to or name
        if not (here / to).exists() or (at and at not in pages[to].ids):
            problems.append(f"{name}: a link to nowhere: {link}")
    for files, text, whole in page.blocks:
        if whole and text.strip("\n") != (here / "examples" / whole).read_text().strip("\n"):
            problems.append(f"{name}: this isn't {whole} as it is in examples/")
        if not files:
            continue
        there = {bare(line) for f in files for line in (here / "examples" / f).read_text().splitlines()}
        output = "".join(said.get(f, "") for f in files)
        for line in text.splitlines():
            shown += 1
            if bare(line) and bare(line) not in there:
                problems.append(f"{name}: not in {' or '.join(files)}: {line}")
            message = line.partition("//!")[2].strip()
            if message and message not in output:
                problems.append(f"{name}: cbelt doesn't say: {message}")

# the library's page has all of it, and says of each function whether it is unsafe
library = (here / "library.html").read_text()
shown_there = re.sub(r"<pre.*?</pre>", "", library, flags=re.S)
header = (pathlib.Path(include) / "cbelt.h").read_text()
code = re.sub(r"/\*.*?\*/", "", header, flags=re.S)
names = set(re.findall(r"^#define (\w+)", (pathlib.Path(include) / "cbelt_lib.h").read_text() + header, re.M))
names |= set(re.findall(r"^[A-Za-z_][^;{}#=\\]*?\b(\w+)\([^;{}\\]*\)[^;{}\\]*[;{]", code, re.M))
names |= set(re.findall(r"^typedef \w+ (\w+);", code, re.M))
names = {n for n in names if not n.startswith(("Cbelt", "CBELT", "__"))}
names |= {"CbeltDie", "CbeltSetDieHook", "CbeltOrder", "Slice", "GrowingArray", "HeapArray", "CBELT_FILL", "Buf",
          "String8", "String8List", "HashMap", "Str8HashMap"}
problems += [f"library.html: {n} isn't on it" for n in sorted(names) if not re.search(rf"(\b|-D){n}\b", shown_there)]
made = set(re.findall(r"Name##(\w+)", header))
problems += [f"library.html: what makes Name{n} isn't on it" for n in sorted(made) if not re.search(rf"(U32Slice|WordArray|Ints){n}\b", shown_there)]
unsafe = set(re.findall(r"^unsafe (\w+)", (pathlib.Path(include) / "cbelt.cbelt").read_text(), re.M)) | {"Str8"}
for row in re.findall(r"<tr><td>(.*?)</td><td>(.*?)</td></tr>", library):
    for name in re.findall(r"<code>(\w+)\(", row[0]):
        if name in names and (name in unsafe) != ("<em>unsafe</em>" in row[1]):
            problems.append(f"library.html: {name} is {'unsafe' if name in unsafe else 'not unsafe'}")
    if "<em>unsafe</em>" not in row[1] and any(n in unsafe for n in re.findall(r"<code>(\w+)", row[0])):
        problems.append(f"library.html: unsafe, and not said: {row[0]}")

print("\n".join(problems) or f"✓ site: {len(said)} examples, {len(pages)} pages, {shown} lines of code, all as cbelt says")
sys.exit(bool(problems))
