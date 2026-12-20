"""The read-aloud code logs the same lines before and after code moves between files. Each LOG_ERR, LOG_INF and
LOG_DBG call becomes the entry "LEVEL|origin|format". The sorted list of entries over all read-aloud files
(a multiset: a duplicate counts) is compared with test/readaloud/read_aloud_log_lines.txt. A change on purpose
updates the record in the same commit:

    python3 test/readaloud/test_log_inventory.py --write

Files, by glob, so new files are counted at once (.cpp and .h): src/audio/ReadAloud*, ReadAlong*,
MarkedPcmOutput* and AudioOwner.cpp; src/activities/reader/ReadAloud*, ReadAlong*, PageFollower* and
FeatureReader*. Two single calls in upstream files count too: the "Highlight stalled:" call in
EpubReaderActivity.cpp and the PANEL "Card:" call in FrontlightPanelActivity.cpp; each must be found once.

The format is the adjacent string literals of the call joined, escapes as written. A format that is not only
literals fails the test, with its file and line. Comments are ignored; so are calls inside string literals.

The self-tests check the scanner on synthetic text and the comparison on the real files, in memory.
"""

from collections import Counter
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
RECORD = ROOT / "test" / "readaloud" / "read_aloud_log_lines.txt"
GLOBS = (
    "src/audio/ReadAloud*",
    "src/audio/ReadAlong*",
    "src/audio/MarkedPcmOutput*",
    "src/audio/AudioOwner.cpp",
    "src/activities/reader/ReadAloud*",
    "src/activities/reader/ReadAlong*",
    "src/activities/reader/PageFollower*",
    "src/activities/reader/FeatureReader*",
)
EXTENSIONS = {".cpp", ".h"}
STALL = "src/activities/reader/EpubReaderActivity.cpp"
CARD = "src/activities/util/FrontlightPanelActivity.cpp"
# Upstream files: only the call whose origin and format start with these are counted.
SINGLES = {STALL: ("TTS", "Highlight stalled:"), CARD: ("PANEL", "Card:")}
# Each area must yield entries, so a broken glob cannot pass with an empty list.
AREAS = ("src/audio/", "src/activities/reader/")

_NOISE = re.compile(
    r"//[^\n]*"
    r"|/\*.*?\*/"
    r'|"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'",
    re.S,
)
_LOG = re.compile(r"\bLOG_(ERR|INF|DBG)\s*\(")
_LITERAL = r'"((?:\\.|[^"\\])*)"'
_ORIGIN = re.compile(rf"\s*{_LITERAL}\s*")
_FORMAT = re.compile(rf"\s*(?:{_LITERAL}\s*)+")


def blank(text, keep_strings):
    """Comments become spaces; with keep_strings False so does the inside of each literal. Offsets are kept."""

    def sub(match):
        token = match.group(0)
        if token.startswith("/"):
            return re.sub(r"[^\n]", " ", token)
        if keep_strings:
            return token
        return token[0] + re.sub(r"[^\n]", " ", token[1:-1]) + token[-1]

    return _NOISE.sub(sub, text)


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def scan(rel, text):
    """(entries, problems) of the LOG calls in `text`. An entry is (LEVEL|origin|format, file:line)."""
    kept = blank(text, keep_strings=True)
    masked = blank(text, keep_strings=False)
    entries = []
    problems = []
    for m in _LOG.finditer(masked):
        where = f"{rel}:{line_of(text, m.start())}"
        depth = 0
        commas = []
        end = None
        for pos in range(m.end() - 1, len(masked)):
            ch = masked[pos]
            if ch in "([{":
                depth += 1
            elif ch in ")]}":
                depth -= 1
                if depth == 0:
                    end = pos
                    break
            elif ch == "," and depth == 1:
                commas.append(pos)
        if end is None:
            problems.append(f"{where}: LOG call is not closed")
            continue
        bounds = [m.end(), *commas, end]
        origin = kept[bounds[0] : bounds[1]]
        fmt = kept[bounds[1] + 1 : bounds[2]] if len(bounds) > 2 else ""
        origin_match = _ORIGIN.fullmatch(origin)
        fmt_match = _FORMAT.fullmatch(fmt)
        if origin_match is None:
            problems.append(f"{where}: the origin is not a string literal: {' '.join(origin.split())}")
        elif fmt_match is None:
            problems.append(f"{where}: the format is not only string literals: {' '.join(fmt.split())}")
        else:
            joined = "".join(re.findall(_LITERAL, fmt))
            entries.append((f"{m.group(1)}|{origin_match.group(1)}|{joined}", where))
    return entries, problems


def sources(root):
    """path -> text of every file the inventory reads."""
    rels = set(SINGLES)
    for pattern in GLOBS:
        rels |= {p.relative_to(root).as_posix() for p in root.glob(pattern) if p.suffix in EXTENSIONS}
    return {rel: (root / rel).read_text(encoding="utf-8") for rel in sorted(rels) if (root / rel).is_file()}


def inventory(texts):
    """(entries, problems) over `texts` (path -> source)."""
    entries = []
    problems = []
    counted = []  # entries from the globbed files, not the two upstream ones
    for rel, text in texts.items():
        found, bad = scan(rel, text)
        if rel not in SINGLES:
            counted += found
        if rel in SINGLES:
            origin, prefix = SINGLES[rel]
            found = [e for e in found if _single(e[0], origin, prefix)]
            if len(found) != 1:
                problems.append(f'{rel}: {len(found)} calls with origin {origin} and format "{prefix}..."; expected one')
            bad = []
        entries += found
        problems += bad
    if not entries:
        problems.append("no LOG calls found")
    for area in AREAS:
        if not any(where.startswith(area) for _, where in counted):
            problems.append(f"no LOG calls found under {area}")
    return entries, problems


def _single(entry, origin, prefix):
    _, got_origin, fmt = entry.split("|", 2)
    return got_origin == origin and fmt.startswith(prefix)


def read_record(path=RECORD):
    return path.read_text(encoding="utf-8").splitlines() if path.is_file() else []


def compare(entries, record):
    """(missing, extra): entries in the record and not in the source, and the reverse (with file:line)."""
    have = Counter(entry for entry, _ in entries)
    want = Counter(record)
    missing = sorted((want - have).elements())
    extra = []
    surplus = have - want
    for entry, where in entries:
        if surplus[entry] > 0:
            surplus[entry] -= 1
            extra.append(f"{entry}  ({where})")
    return missing, sorted(extra)


def problems_for(texts, record):
    entries, problems = inventory(texts)
    missing, extra = compare(entries, record)
    problems += [f"in the record, not in the source: {entry}" for entry in missing]
    problems += [f"in the source, not in the record: {entry}" for entry in extra]
    return problems


def write_record(root=ROOT):
    entries, problems = inventory(sources(root))
    if problems:
        raise SystemExit("\n".join(problems))
    RECORD.write_text("".join(f"{entry}\n" for entry in sorted(e for e, _ in entries)), encoding="utf-8")
    print(f"wrote {len(entries)} lines to {RECORD.relative_to(root)}; review the diff before committing")


class ScannerTest(unittest.TestCase):
    def scan(self, text):
        return scan("x.cpp", text)

    def test_adjacent_literals_across_lines_are_joined(self):
        text = 'LOG_INF("TTS",\n        "Start: voice %u, "\n        "battery %u%%", a, b);\n'
        entries, problems = self.scan(text)
        self.assertEqual(problems, [])
        self.assertEqual(entries, [("INF|TTS|Start: voice %u, battery %u%%", "x.cpp:1")])

    def test_literal_with_parens_commas_percent_and_escapes(self):
        text = r'LOG_DBG("T", "a (b), c)) %% \"q\" \\", f(")", 2));' + "\n"
        entries, problems = self.scan(text)
        self.assertEqual(problems, [])
        self.assertEqual(entries, [("DBG|T|a (b), c)) %% \\\"q\\\" \\\\", "x.cpp:1")])

    def test_other_arguments_may_hold_literals_and_calls(self):
        text = 'LOG_ERR("T", "x %s %c", names[std::min(1, 2)], \',\');\nLOG_INF("T", "y");\n'
        entries, problems = self.scan(text)
        self.assertEqual(problems, [])
        self.assertEqual([e for e, _ in entries], ["ERR|T|x %s %c", "INF|T|y"])

    def test_calls_in_comments_and_literals_are_ignored(self):
        text = (
            '// LOG_ERR("T", "line comment");\n'
            '/* LOG_ERR("T", "block\n comment"); */\n'
            'const char* s = "LOG_ERR(\\"T\\", \\"in a string\\")";\n'
            'LOG_INF("T", "real // not a comment");\n'
        )
        entries, problems = self.scan(text)
        self.assertEqual(problems, [])
        self.assertEqual(entries, [("INF|T|real // not a comment", "x.cpp:5")])

    def test_call_in_the_middle_of_a_line(self):
        text = 'if (x) LOG_ERR("T", "a %u", f(1, 2));\n'
        entries, problems = self.scan(text)
        self.assertEqual(problems, [])
        self.assertEqual(entries, [("ERR|T|a %u", "x.cpp:1")])

    def test_a_format_that_is_not_literals_is_reported_with_its_line(self):
        text = '\nLOG_ERR("T", fmt, a);\nLOG_ERR("T", "a" FMT_X "b");\nLOG_ERR(tag, "a");\n'
        entries, problems = self.scan(text)
        self.assertEqual(entries, [])
        self.assertEqual(len(problems), 3)
        self.assertTrue(problems[0].startswith("x.cpp:2:"), problems)
        self.assertTrue(problems[1].startswith("x.cpp:3:"), problems)
        self.assertTrue(problems[2].startswith("x.cpp:4:"), problems)

    def test_other_macros_are_not_log_calls(self):
        entries, problems = self.scan('MY_LOG_INF("T", "a");\nLOG_INFO("T", "b");\n')
        self.assertEqual((entries, problems), ([], []))


class InventoryTest(unittest.TestCase):
    """The comparison on the real files, changed in memory."""

    @classmethod
    def setUpClass(cls):
        cls.texts = sources(ROOT)
        cls.record = read_record()

    def locate(self, fragment):
        """The one read-aloud file that holds `fragment`, wherever the code moved."""
        hits = [rel for rel, text in self.texts.items() if fragment in text and rel not in SINGLES]
        self.assertEqual(len(hits), 1, (fragment, hits))
        return hits[0]

    def call_text(self, rel, fragment):
        """The whole LOG statement in `rel` that holds `fragment`, through its line end."""
        text = self.texts[rel]
        at = text.index(fragment)
        start = text.rfind("LOG_", 0, at)
        return text[start : text.index(";\n", at) + 2]

    def changed(self, rel, old, new):
        texts = dict(self.texts)
        self.assertEqual(texts[rel].count(old), 1, (rel, old))
        texts[rel] = texts[rel].replace(old, new)
        return texts

    def test_real_files_match_the_record(self):
        problems = problems_for(self.texts, self.record)
        self.assertEqual(problems, [], "\n" + "\n".join(problems))

    def test_a_changed_format_is_one_missing_and_one_extra(self):
        rel = self.locate("Sound ready after")
        texts = self.changed(rel, "Sound ready after %lu ms", "Sound ready in %lu ms")
        problems = problems_for(texts, self.record)
        self.assertEqual(len(problems), 2, problems)
        self.assertIn("in the record, not in the source: INF|TTS|Sound ready after %lu ms: waits", problems[0])
        self.assertIn("in the source, not in the record: INF|TTS|Sound ready in %lu ms: waits", problems[1])
        self.assertIn(f"({rel}:", problems[1])

    def test_a_deleted_call_is_missing(self):
        rel = self.locate("Sound ready after")
        old = self.call_text(rel, "Sound ready after")
        problems = problems_for(self.changed(rel, old, ""), self.record)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("in the record, not in the source: INF|TTS|Sound ready after", problems[0])

    def test_a_duplicated_call_is_extra(self):
        rel = self.locate("Sound ready after")
        old = self.call_text(rel, "Sound ready after")
        problems = problems_for(self.changed(rel, old, old + old), self.record)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("in the source, not in the record: INF|TTS|Sound ready after", problems[0])

    def test_a_call_moved_between_files_changes_nothing(self):
        src = self.locate("Sound ready after")
        dst = "src/audio/AudioOwner.cpp"
        call = self.call_text(src, "Sound ready after")
        texts = self.changed(src, call, "")
        texts[dst] = texts[dst] + "\nvoid moved() {\n" + call + "}\n"
        self.assertEqual(problems_for(texts, self.record), [])

    def test_a_missing_single_call_fails(self):
        texts = self.changed(STALL, '"Highlight stalled: unit', '"Highlight unit')
        problems = problems_for(texts, self.record)
        self.assertTrue(any(p.startswith(f"{STALL}: 0 calls") for p in problems), problems)

    def test_a_second_single_call_fails(self):
        extra = 'void again() { LOG_INF("PANEL", "Card: again"); }\n'
        texts = dict(self.texts)
        texts[CARD] = texts[CARD] + extra
        problems = problems_for(texts, self.record)
        self.assertTrue(any(p.startswith(f"{CARD}: 2 calls") for p in problems), problems)

    def test_a_non_literal_format_in_a_read_aloud_file_fails(self):
        rel = self.locate("Sound ready after")
        texts = self.changed(rel, '"Sound ready after %lu ms: waits for the first highlight"', "FORMAT")
        problems = problems_for(texts, self.record)
        self.assertTrue(any(p.startswith(f"{rel}:") and "not only string literals" in p for p in problems), problems)

    def test_empty_source_fails(self):
        problems = problems_for({}, [])
        self.assertIn("no LOG calls found", problems)

    def test_an_area_without_calls_fails(self):
        texts = {rel: t for rel, t in self.texts.items() if rel in SINGLES or not rel.startswith("src/activities/reader/")}
        problems = problems_for(texts, self.record)
        self.assertIn("no LOG calls found under src/activities/reader/", problems)


if __name__ == "__main__":
    if "--write" in sys.argv:
        write_record()
    else:
        unittest.main()
