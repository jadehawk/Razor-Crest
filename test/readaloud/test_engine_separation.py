"""The read-aloud engines stay apart. The voice (Read Aloud: ReadAloudService, and ReadAloudReader in the reader)
and the narration (Read Along: ReadAlongService and ReadAlongReader) share only the session (ReadAloudSession),
its output (MarkedPcmOutput) and the page follower (PageFollower). Each check fails when a file names a symbol of
the other side:

(1) The Read Along service files never name the voice (VOICE_SYMBOLS).
(2) The Read Aloud service files never name the narration (NARRATION_SYMBOLS).
(3) The output files name neither feature, nor the session that knows them (OUTPUT_SYMBOLS and both lists).
(4) The Read Along reader files never name the voice.
(5) The Read Aloud reader files never name the narration.
(6) The page follower files name neither feature.

The reader dispatcher (FeatureReader) joins both features and is not checked. It sends a narration's paragraph
skip through the voice feeder's text tools (ReadAloudReader::skipTarget), so a change to them moves those skips.

Names are matched as whole identifiers, outside comments and string or character literals.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
ALONG = ("src/audio/ReadAlongService.h", "src/audio/ReadAlongService.cpp")
ALOUD = ("src/audio/ReadAloudService.h", "src/audio/ReadAloudService.cpp")
OUTPUT = ("src/audio/MarkedPcmOutput.h", "src/audio/MarkedPcmOutput.cpp")
ALONG_READER = ("src/activities/reader/ReadAlongReader.h", "src/activities/reader/ReadAlongReader.cpp")
ALOUD_READER = ("src/activities/reader/ReadAloudReader.h", "src/activities/reader/ReadAloudReader.cpp")
FOLLOWER = ("src/activities/reader/PageFollower.h", "src/activities/reader/PageFollower.cpp")
FILES = ALONG + ALOUD + OUTPUT + ALONG_READER + ALOUD_READER + FOLLOWER

VOICE_SYMBOLS = (
    "ReadAloudService",
    "ReadAloudReader",
    "READ_ALOUD_VOICE",
    "VoiceId",
    "SpeechItem",
    "enqueue",
    "importLexicon",
    "selfTestRequest",
    "slotQueued_",
    "synthAlive_",
)
NARRATION_SYMBOLS = (
    "ReadAlongService",
    "ReadAlongReader",
    "NarrationBook",
    "READ_ALONG",
    "NarrationSpine",
    "NarrationSpinePtr",
    "NarrationTrack",
    "NarrationConfig",
    "narrate",
    "queueNextSpine",
    "startNarration",
    "narr_",
    "clipsLeft_",
)
OUTPUT_SYMBOLS = ("Feature", "ReadAloudSession", "READ_ALOUD")

# (check, files, names they must not use, what the names are)
CHECKS = (
    (1, ALONG, VOICE_SYMBOLS, "the voice"),
    (2, ALOUD, NARRATION_SYMBOLS, "the narration"),
    (3, OUTPUT, OUTPUT_SYMBOLS + VOICE_SYMBOLS + NARRATION_SYMBOLS, "a feature or the session"),
    (4, ALONG_READER, VOICE_SYMBOLS, "the voice"),
    (5, ALOUD_READER, NARRATION_SYMBOLS, "the narration"),
    (6, FOLLOWER, VOICE_SYMBOLS + NARRATION_SYMBOLS, "a feature"),
)

# Comments and string or character literals.
_NOISE = re.compile(
    r"//[^\n]*"
    r"|/\*.*?\*/"
    r'|"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'",
    re.S,
)


def strip(text):
    """Blanks comments and literals, keeping line breaks so line numbers stay."""
    return _NOISE.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)


def check_files(texts):
    """Every broken rule in `texts` (path -> source); empty when the engines stay apart."""
    missing = [rel for rel in FILES if rel not in texts]
    if missing:
        return [f"{rel} is missing" for rel in missing]
    problems = []
    for number, files, names, what in CHECKS:
        pattern = re.compile(r"\b(" + "|".join(re.escape(name) for name in names) + r")\b")
        for rel in files:
            clean = strip(texts[rel])
            for m in pattern.finditer(clean):
                line = clean.count("\n", 0, m.start()) + 1
                problems.append(f"({number}) {rel}:{line}: names {what} ({m.group(1)})")
    return problems


def check(root):
    texts = {rel: (root / rel).read_text(encoding="utf-8") for rel in FILES if (root / rel).is_file()}
    return check_files(texts)


PLANTED = {
    ALONG[0]: """\
// Read-along: the voice (ReadAloudService, READ_ALOUD_VOICE) is not named here.
class ReadAlongService final : public SessionEngine {
  uint32_t narrate(const NarrationSpinePtr& spine, uint32_t clip);
  bool narrated_ = false;
};
#define READ_ALONG readaloud::ReadAlongService::instance()
""",
    ALONG[1]: """\
uint32_t ReadAlongService::narrate(const NarrationSpinePtr& spine, const uint32_t clip) {
  LOG_INF("TTS", "enqueue is the voice's");
  ready = decoder.flush();
  return READ_ALOUD.generation();
}
""",
    ALOUD[0]: """\
// A book with its own narration plays that instead of a voice (ReadAlongService.h, narrate()).
class ReadAloudService final : public SessionEngine {
  bool enqueue(const SpeechItem& utterance);
  bool narrating() const;
};
#define READ_ALOUD_VOICE readaloud::ReadAloudService::instance()
""",
    ALOUD[1]: """\
bool ReadAloudService::enqueue(const SpeechItem& utterance) {
  if (READ_ALOUD.narrating()) return false;  // not while narrate() plays
  const char* clip = "narr_";
  return true;
}
""",
    OUTPUT[0]: """\
// The output of the voice (ReadAloudService) and the narration (ReadAlongService).
class MarkedPcmOutput {
  void stopStream(audiocore::AudioUser user);
};
""",
    OUTPUT[1]: """\
void MarkedPcmOutput::stopStream(const audiocore::AudioUser user) { OUTPUT_LINK.stopStream(user); }
""",
    ALONG_READER[0]: """\
// The narration's side of the reader; the voice's is ReadAloudReader.
class ReadAlongReader {
  bool narrateFrom(uint16_t spine, uint32_t offset);
  NarrationBook& narration_;
};
""",
    ALONG_READER[1]: """\
bool ReadAlongReader::narrateFrom(const uint16_t spine, const uint32_t offset) {
  follower_.newGeneration(READ_ALONG.narrate(clips, clip));
  return true;
}
""",
    ALOUD_READER[0]: """\
// The voice's side of the reader; a narration plays through ReadAlongReader.
class ReadAloudReader {
  bool jumpTo(uint16_t spine, uint32_t offset, int minPage);
  VoiceId voice_ = VoiceId::Emma;
};
""",
    ALOUD_READER[1]: """\
bool ReadAloudReader::enqueueSentence(const Utterance& sentence, const int page) {
  return READ_ALOUD_VOICE.enqueue(item);
}
""",
    FOLLOWER[0]: """\
// Follows the voice (ReadAloudReader) or the narration (ReadAlongReader).
class PageFollower {
  void newGeneration(uint32_t generation);
};
""",
    FOLLOWER[1]: """\
void PageFollower::newGeneration(const uint32_t generation) { generation_ = generation; }
""",
}


def planted(rel, old, new):
    texts = dict(PLANTED)
    assert texts[rel].count(old) == 1, (rel, old)
    texts[rel] = texts[rel].replace(old, new)
    return texts


class PlantedTreeTest(unittest.TestCase):
    def assertOnly(self, number, texts):
        problems = check_files(texts)
        self.assertTrue(problems, "the wrong tree passed")
        self.assertEqual([p for p in problems if not p.startswith(f"({number})")], [], problems)

    def test_correct_tree_passes(self):
        self.assertEqual(check_files(PLANTED), [])

    def test_missing_file_fails(self):
        texts = dict(PLANTED)
        del texts[ALONG[1]]
        self.assertEqual(check_files(texts), [f"{ALONG[1]} is missing"])

    def test_1_read_along_names_the_voice(self):
        cases = {
            "calls the voice": (ALONG[1], "  return READ_ALOUD.generation();\n",
                                "  READ_ALOUD_VOICE.flush();\n  return READ_ALOUD.generation();\n"),
            "uses a voice type": (ALONG[0], "  bool narrated_ = false;\n", "  VoiceId voice;\n"),
            "names the voice class": (ALONG[1], "ReadAlongService::narrate", "ReadAloudService::narrate"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(1, planted(*change))

    def test_2_read_aloud_names_the_narration(self):
        cases = {
            "calls the narration": (ALOUD[1], "  return true;\n", "  return READ_ALONG.narrate(nullptr, 0) != 0;\n"),
            "uses a narration type": (ALOUD[0], "  bool narrating() const;\n", "  NarrationSpinePtr spine_;\n"),
            "keeps narration state": (ALOUD[1], '  const char* clip = "narr_";\n', "  narr_ = nullptr;\n"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(2, planted(*change))

    def test_3_output_names_a_feature(self):
        cases = {
            "asks the feature": (OUTPUT[0], "  void stopStream(audiocore::AudioUser user);\n",
                                 "  void stopStream(audiocore::AudioUser user);\n  Feature feature;\n"),
            "calls the session": (OUTPUT[1], "OUTPUT_LINK.stopStream(user);", "READ_ALOUD.stop();"),
            "calls an engine": (OUTPUT[1], "OUTPUT_LINK.stopStream(user);", "READ_ALONG.narrate(nullptr, 0);"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(3, planted(*change))

    def test_4_read_along_reader_names_the_voice(self):
        cases = {
            "calls the voice": (ALONG_READER[1], "  return true;\n", "  READ_ALOUD_VOICE.flush();\n  return true;\n"),
            "holds the voice reader": (ALONG_READER[0], "  NarrationBook& narration_;\n", "  ReadAloudReader& aloud_;\n"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(4, planted(*change))

    def test_5_read_aloud_reader_names_the_narration(self):
        cases = {
            "calls the narration": (ALOUD_READER[1], "return READ_ALOUD_VOICE.enqueue(item);",
                                    "return READ_ALONG.narrate(nullptr, 0) != 0;"),
            "holds the narration": (ALOUD_READER[0], "  VoiceId voice_ = VoiceId::Emma;\n",
                                    "  NarrationBook* narration_ = nullptr;\n"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(5, planted(*change))

    def test_6_follower_names_a_feature(self):
        cases = {
            "asks the voice": (FOLLOWER[1], "{ generation_ = generation; }",
                               "{ generation_ = READ_ALOUD_VOICE.flush(); }"),
            "holds a feeder": (FOLLOWER[0], "  void newGeneration(uint32_t generation);\n",
                               "  void newGeneration(uint32_t generation);\n  ReadAlongReader* along_ = nullptr;\n"),
        }
        for name, change in cases.items():
            with self.subTest(case=name):
                self.assertOnly(6, planted(*change))


class RepositoryTest(unittest.TestCase):
    def test_engines_stay_apart(self):
        problems = check(ROOT)
        self.assertEqual(problems, [], "\n" + "\n".join(problems))


if __name__ == "__main__":
    unittest.main()
