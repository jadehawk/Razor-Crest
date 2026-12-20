"""The calls that tie each read-aloud panel to its feature, in the reader. Each check fails when its call
disappears from its function:

(1) onReaderMenuConfirm() opens the Read Aloud panel for the voice and the Book narration panel for the
    narration: swapped, each panel would start the other feature.
(2) openReadAloudPanel() starts the panel's own feature on its Start result.
(3) prepareReadAloudStart() readies the feature it was given, not one of its own choosing.
(4) restartReadAloud() keeps the session's feature: a settings change never switches the voice and the
    narration.
(5) FeatureReader::prepare() takes the feature it is given: deciding by the book's narration again would let
    the voice read in place of a narration that cannot play.
(6) BookAudioPanelActivity::buildScreen() gives each drawn row its place as the tap value: the list drops a tap
    whose value is not below listCount(), so a row id there would leave most settings rows dead to touch.
    onRowAction() maps the place through the drawn order.

A function is read from its column-0 definition line to the next column-0 closing brace, so the files must
stay clang-formatted. Comments are ignored.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
READER = "src/activities/reader/EpubReaderActivity.cpp"
DISPATCHER = "src/activities/reader/FeatureReader.cpp"
PANEL = "src/activities/reader/BookAudioPanelActivity.cpp"
FILES = (READER, DISPATCHER, PANEL)

_COMMENTS = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)

# (check, file, function, required patterns, what is missing)
CHECKS = (
    (1, READER, "EpubReaderActivity::onReaderMenuConfirm",
     (r"MenuAction::READ_ALOUD_PANEL\s*:\s*openReadAloudPanel\s*\(\s*readaloud::Feature::Voice\s*\)",
      r"MenuAction::READ_ALONG_PANEL\s*:\s*openReadAloudPanel\s*\(\s*readaloud::Feature::Narration\s*\)"),
     "does not open each panel with its own feature"),
    (2, READER, "EpubReaderActivity::openReadAloudPanel", (r"\bstartReadAloud\s*\(\s*feature\s*\)",),
     "does not start the panel's feature (startReadAloud(feature))"),
    (3, READER, "EpubReaderActivity::prepareReadAloudStart", (r"\breadAloud\.prepare\s*\([^;]*,\s*feature\s*\)",),
     "does not prepare the feature it was given"),
    (4, READER, "EpubReaderActivity::restartReadAloud", (r"\breadAloud\.prepare\s*\([^;]*,\s*readAloud\.feature\s*\(\s*\)\s*\)",),
     "does not keep the session's feature"),
    (5, DISPATCHER, "FeatureReader::prepare", (r"\bprepared_\s*=\s*feature\s*;",),
     "does not take the feature it is given"),
    (6, PANEL, "BookAudioPanelActivity::buildScreen",
     (r"\.actionValue\s*=\s*static_cast<int16_t>\(\s*i\s*\)", r"\bdrawnOrder\s*\[\s*i\s*\]\s*=\s*row\s*;"),
     "does not give each row its drawn place as the tap value"),
    (7, PANEL, "BookAudioPanelActivity::onRowAction", (r"\bdrawnOrder\s*\[\s*event\.value\s*\]",),
     "does not map a tap through the drawn order"),
)


def body(text, name):
    """The body of the one column-0 definition of `name`, or None."""
    found = []
    for m in re.finditer(rf"(?m)^[^\n]*\b{re.escape(name)}\s*\(", text):
        if m.group(0).startswith((" ", "\t")):
            continue
        open_brace = text.find("{", m.end())
        semicolon = text.find(";", m.end())
        if open_brace < 0 or (0 <= semicolon < open_brace):
            continue  # a declaration
        close = re.compile(r"(?m)^\}[ \t]*$").search(text, open_brace)
        if close:
            found.append(text[open_brace : close.end()])
    return found[0] if len(found) == 1 else None


def check_files(texts):
    """Every broken rule in `texts` (path -> source); empty when the wiring holds."""
    problems = [f"{rel} is missing" for rel in FILES if rel not in texts]
    if problems:
        return problems
    clean = {rel: _COMMENTS.sub("", texts[rel]) for rel in FILES}
    for number, rel, function, patterns, missing in CHECKS:
        span = body(clean[rel], function)
        if span is None:
            problems.append(f"({number}) {rel}: no single definition of {function}()")
            continue
        if not all(re.search(p, span) for p in patterns):
            problems.append(f"({number}) {rel}: {function}() {missing}")
    return problems


def repository():
    return {rel: (ROOT / rel).read_text(encoding="utf-8") for rel in FILES if (ROOT / rel).is_file()}


class RepositoryTest(unittest.TestCase):
    def test_the_panels_are_wired(self):
        problems = check_files(repository())
        self.assertEqual(problems, [], "\n" + "\n".join(problems))


class RevertTest(unittest.TestCase):
    """Each rule's line changed in the real source fails that rule alone."""

    def assertOnly(self, number, pattern, replacement="", rel=READER):
        texts = repository()
        texts[rel], count = re.subn(pattern, replacement, texts[rel])
        self.assertEqual(count, 1, f"the pattern for check {number} must match once in {rel}")
        problems = check_files(texts)
        self.assertTrue(problems, f"check {number} passed without its line")
        self.assertEqual([p for p in problems if not p.startswith(f"({number})")], [], problems)

    def test_1_panels_swapped(self):
        self.assertOnly(1, r"openReadAloudPanel\(readaloud::Feature::Voice\)",
                        "openReadAloudPanel(readaloud::Feature::Narration)")

    def test_2_start_ignores_the_panel(self):
        self.assertOnly(2, r"startReadAloud\(feature\);", "startReadAloud(readAloud.chooseFeature(*epub));")

    def test_3_prepare_chooses_its_own(self):
        self.assertOnly(3, r"readAloud\.prepare\(\*epub, firstPage, feature\)",
                        "readAloud.prepare(*epub, firstPage, readAloud.chooseFeature(*epub))")

    def test_4_restart_switches_feature(self):
        self.assertOnly(4, r"readAloud\.prepare\(\*epub, firstPage, readAloud\.feature\(\)\)",
                        "readAloud.prepare(*epub, firstPage, readAloud.chooseFeature(*epub))")

    def test_6_tap_value_is_the_row_id(self):
        self.assertOnly(6, r"actionValue = static_cast<int16_t>\(i\);", "actionValue = static_cast<int16_t>(row);",
                        rel=PANEL)

    def test_7_tap_is_not_mapped(self):
        self.assertOnly(7, r"row = drawnOrder\[event\.value\];", "row = static_cast<Row>(event.value);", rel=PANEL)

    def test_5_prepare_decides_by_the_book(self):
        self.assertOnly(5, r"prepared_ = feature;",
                        "prepared_ = narration_.inspect(epub).status == NarrationInfo::Status::Ready ? Feature::Narration"
                        " : Feature::Voice;", rel=DISPATCHER)


if __name__ == "__main__":
    unittest.main()
