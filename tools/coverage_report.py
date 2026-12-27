#!/usr/bin/env python3
"""What the tests have run, out of what `make coverage` leaves in a directory: see docs/TESTING.md.

    python3 tools/coverage_report.py build/coverage [--floor tests/coverage.json]

Read there:
    tree            the sources and what was built of them
    images/NAME     the engine as each of the builds below makes it, core.elf, core.bin and caissa.rel
    6502, exact     a file of every run of the simulator, from the tests and from test-exact: see tools/sim/nmos6502.h
    python.json     what coverage.py says of tools/
Written: summary.txt and summary.json, and never.txt, the instructions that no test runs and the branches of which only
one way was gone.

An instruction is what the assembler has read as one: with -g it notes the source line of each, and of nothing else, so
data is never taken for code. The one exception is .byte 0x2C, a BIT that skips the next instruction; it is code, too. An
instruction of a macro counts once for each place where the macro is used, under the line that uses it. The builds of
the engine have most of their code in common: an instruction counts once, and has run if it ran in any of them. A branch has two ways, taken and not taken, but one where
the source says "; always". In a macro it has two, for the source line is that of the use; --mark gives these branches a
name, always_..., in a copy of the source, which changes no byte, and so the summary can say how many of the missing ways are
theirs. A run counts if what it loaded is the engine byte for byte, by tools/place.py wherever it lies.

--floor compares: exit code 1 if fewer of the engine's instructions or branch ways ran than the file says, if one never ran
or a branch
went only one way that the file has no reason for, if a reason has become wrong, or if a branch was not taken that always
is."""
import argparse
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

import place

RAN, TAKEN, NOT_TAKEN = 1, 2, 4                     # nmos6502.h
BIT = re.compile(r"\s*\.byte 0x2C\b")
NOTHING = re.compile(r"\s*(\w+:)?\s*(;.*)?$")        # but perhaps a name
ALWAYS = re.compile(r";.*\balways\b")
BRANCHES = range(0x10, 0x100, 0x20)


class Image:
    """One build: which instruction is at which place. code is {place: (file, line, how many-th of that line)}."""

    def __init__(self, directory, sources, mos):
        self.data, self.rel = (directory / "core.bin").read_bytes(), (directory / "caissa.rel").read_bytes()
        elf = directory / "core.elf"
        names = [line.split() for line in run(mos / "llvm-nm", elf).splitlines()]
        self.start = next(int(at, 16) for at, _, name in names if name == "image_start")
        constant = re.compile(r"[A-Z]")
        self.labels = sorted((int(at, 16) - self.start, name) for at, kind, name in names
                             if not (kind in "aA" and constant.match(name)) and int(at, 16) >= self.start)
        self.always = {at for at, name in self.labels if name.startswith("always_")}
        self.labels = [(at, name) for at, name in self.labels if not name.startswith("always_")]
        rows, file = {}, None
        for line in run(mos / "llvm-dwarfdump", "--debug-line", elf).splitlines():
            if found := re.match(r'\s+name: "(.*)"', line):         # each source has a table of its own, with one file
                file = Path(found[1]).name
            elif (found := re.match(r"0x([0-9a-f]+) +(\d+) ", line)) and "end_sequence" not in line:
                rows[int(found[1], 16) - self.start] = file, int(found[2])
        for at, (file, line) in list(rows.items()):
            while line > 1 and NOTHING.match(sources[file][line - 2]):
                line -= 1
            if line > 1 and BIT.match(sources[file][line - 2]):
                assert self.data[at - 1] == 0x2C, (file, line)
                rows[at - 1] = file, line - 1
        self.code, counted = {}, Counter()
        for at, where in sorted(rows.items()):
            self.code[at] = *where, counted[where]
            counted[where] += 1

    def label(self, at):
        """The last name before a place, and how far it is."""
        place, name = max(label for label in self.labels if label[0] <= at)
        return f"{name}+{at - place}" if at > place else name

    def is_of(self, data):
        """Has a run loaded this build, wherever it was placed? A test may have put a fault into it. The header says where
        WORK, TT and ZP are, and the first jump where the image is."""
        if len(data) != len(self.data):
            return False
        base = data[2] - self.data[2] + (self.start >> 8) & 0xFF
        try:
            return data == place.place(self.rel, base << 8, data[0x28] << 8, data[0x2A] << 8, data[0x2C])
        except place.Refused:
            return False


def mark(directory):
    """A name for each branch in a macro that is always taken."""
    for file in directory.glob("*.s"):
        lines, inside = file.read_text().split("\n"), False
        for number, line in enumerate(lines, 1):
            inside = (inside or ".macro" in line) and ".endm" not in line
            if inside and ALWAYS.search(line):
                lines[number - 1] = f"always_{number}_\\@:{line}"
        file.write_text("\n".join(lines))


def run(*command):
    return subprocess.run(command, check=True, capture_output=True, text=True).stdout


def happened(images, directories):
    """{instruction: what happened there, in all runs}, and how many files were of none of the builds."""
    seen, strange, sums = defaultdict(int), 0, {}
    for file in (file for directory in directories for file in directory.iterdir()):
        data = file.read_bytes()
        data, flags = data[:len(data) // 2], data[len(data) // 2:]
        sums[data] = bytes(a | b for a, b in zip(sums[data], flags)) if data in sums else flags
    for data, flags in sums.items():
        image = next((image for image in images if image.is_of(data)), None)
        if not image:
            strange += 1
            continue
        for at, flag in enumerate(flags):
            if flag:
                assert at in image.code, f"what ran at {image.label(at)} is no instruction of a source"
                seen[image.code[at]] |= flag
    return seen, strange


def engine(images, seen, sources):
    """By source: instructions, those that ran, branch ways, those that were gone. Then what never ran, the branches that
    went only one way without a source that says so, those that are always taken by the source but were not, and how many
    of the missing ways are of branches in macros that are always taken."""
    table = defaultdict(lambda: [0, 0, 0, 0])
    every = {}
    for image in images:
        for at, where in image.code.items():
            every.setdefault(where, (image, at))
    never, one_way, wrong, in_macros = [], [], [], 0
    for where, (image, at) in sorted(every.items()):
        count, flags = table[where[0]], seen.get(where, 0)
        count[0] += 1
        count[1] += flags & RAN
        if image.data[at] in BRANCHES:
            always = bool(ALWAYS.search(sources[where[0]][where[1] - 1]))
            count[2] += 2 - always
            count[3] += bool(flags & TAKEN) + (bool(flags & NOT_TAKEN) and not always)
            in_macros += at in image.always and not flags & NOT_TAKEN
            always |= at in image.always
            if always and flags & NOT_TAKEN:
                wrong.append(f"{where[0]}:{where[1]} {image.label(at)}: always taken, says the source, but it was not")
            elif not always and flags & RAN and flags & (TAKEN | NOT_TAKEN) != TAKEN | NOT_TAKEN:
                one_way.append((where, image.label(at), "never taken" if flags & NOT_TAKEN else "always taken"))
        if not flags & RAN:
            never.append((where, image.label(at)))
    return dict(table), never, one_way, wrong, in_macros


def model(tree, cc):
    """By source of model/: lines, and those that ran. gcov of the compiler that built it."""
    lines = defaultdict(dict)
    clang = "clang" in run(*cc.split(), "--version")
    gcov = ["xcrun", "llvm-cov", "gcov"] if sys.platform == "darwin" else ["llvm-cov", "gcov"] if clang else ["gcov"]
    for notes in sorted(tree.glob("build/**/*.gcda")):
        text = subprocess.run([*gcov, "-t", notes.relative_to(tree)], cwd=tree, check=True, capture_output=True, text=True).stdout
        file = None
        for line in text.splitlines():
            count, number, rest = (line.split(":", 2) + ["", ""])[:3]
            if number.strip() == "0" and rest.startswith("Source:"):
                file = rest[7:]
            elif number.strip().isdigit() and count.strip() != "-" and file and re.fullmatch(r"model/\w+\.c", file):
                ran = count.strip().rstrip("*") not in ("#####", "=====")
                lines[Path(file).name][int(number)] = lines[Path(file).name].get(int(number), False) or ran
    return {file: [len(at), sum(at.values())] for file, at in sorted(lines.items())}


def python(report):
    files = json.loads(report.read_text())["files"]
    return {file: [of["summary"]["num_statements"], of["summary"]["covered_lines"]] for file, of in sorted(files.items())
            if of["summary"]["num_statements"]}


def total(table):
    return [sum(column) for column in zip(*table.values())]


def share(ran, of):
    """Rounded down, so that 100 is said of nothing less."""
    return int(1000 * ran / of) / 10 if of else 100.0


def judge(floor, table, never, one_way, sources):
    """What is wrong, by the file of the floor."""
    said, (instructions, ran, ways, gone) = [], total(table)
    for name, now in (("instructions", share(ran, instructions)), ("branch ways", share(gone, ways))):
        if now < floor["floor"][name]:
            said.append(f"{name}: {now} %, and the floor is {floor['floor'][name]} %")
    for name, found, but in ("never", never, "it ran"), ("one way", one_way, "it went both"):
        reasons = {(file, label) for file, labels in floor[name].items() for label in labels}
        met = {(where[0], label): where[1] for where, label, *_ in found}
        said += [f"{name}: {file} has no reason for line {met[key]}, {label}: {sources[file][met[key] - 1].strip()}"
                 for key in sorted(met.keys() - reasons) for file, label in [key]]
        said += [f"{name}: {file} has a reason for {label}, but {but}, or it is no more" for file, label in sorted(reasons - met.keys())]
    return said


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--mark", action="store_true", help="the directory is a copy of src/: name the branches in macros")
    parser.add_argument("--mos", type=Path, help="the bin directory of llvm-mos")
    parser.add_argument("--cc", default="cc", help="the compiler of the model")
    parser.add_argument("--floor", type=Path)
    options = parser.parse_args()
    if options.mark:
        return mark(options.directory)
    where, tree = options.directory, options.directory / "tree"
    sources = {file.name: file.read_text().splitlines() for file in [*(tree / "src").glob("*.s"), tree / "build/6502/tables.s"]}
    images = [Image(directory, sources, options.mos) for directory in sorted((where / "images").iterdir())]

    seen, strange = happened(images, [where / "6502"])
    table, never, one_way, wrong, in_macros = engine(images, seen, sources)
    second = {}
    if any((where / "exact").iterdir()):
        second = engine(images, happened(images, [where / "6502", where / "exact"])[0], sources)[0]
    parts = {"engine": table, "engine, test-exact too": second, "model": model(tree, options.cc), "python": python(where / "python.json")}

    lines = []
    for title, part in parts.items():
        if not part:
            continue
        ways = len(total(part)) == 4
        lines += [f"{title:<34}{'instructions' if ways else 'lines':>14}{'ran':>8}{'%':>8}"
                  + (f"{'branch ways':>14}{'gone':>8}{'%':>8}" if ways else "")]
        for name, count in [*part.items(), ("together", total(part))]:
            lines += [f"  {name:<32}" + "".join(f"{of:>14}{ran:>8}{share(ran, of):>8}" for of, ran in zip(count[::2], count[1::2]))]
        if title == "engine":
            _, _, all_ways, gone = total(part)
            lines += [f"  of the {all_ways - gone} missing ways {in_macros} are of branches in macros that are always taken"]
        lines += [""]
    (where / "summary.txt").write_text("\n".join(lines))
    (where / "summary.json").write_text(json.dumps({title: {**part, "together": total(part)} for title, part in parts.items() if part},
                                                   indent=1) + "\n")
    text = [f"{file}:{line} {label}: {sources[file][line - 1].strip()}" for (file, line, _), label in never]
    ways = [f"{file}:{line} {label}: {sources[file][line - 1].strip()}: {what}" for (file, line, _), label, what in one_way]
    (where / "never.txt").write_text("\n".join([f"{len(text)} instructions never ran:", *text, "",
                                                f"{len(ways)} more branches went only one way:", *ways]) + "\n")
    print("\n".join(lines))
    print(f"{len(text)} instructions never ran and {len(ways)} more branches went only one way: {where / 'never.txt'}")
    if strange:
        print(f"left out: {strange} images with a fault that a test has put there, or of another size")
    if options.floor:
        wrong += judge(json.loads(options.floor.read_text()), table, never, one_way, sources)
        print("\n".join(wrong), file=sys.stderr, end="\n" if wrong else "")
        sys.exit(bool(wrong))


if __name__ == "__main__":
    main()
