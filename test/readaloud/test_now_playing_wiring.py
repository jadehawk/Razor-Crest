"""Check the real Razor-Crest control card and shared playback session."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
PANEL = (ROOT / "src/activities/util/FrontlightPanelActivity.cpp").read_text("utf8")
PLAYER = (ROOT / "src/activities/settings/AudiobookActivity.cpp").read_text("utf8")
SESSION = (ROOT / "src/activities/settings/AudiobookSession.cpp").read_text("utf8")


class HybridControls(unittest.TestCase):
    def test_card_facts(self):
        for source in ("READ_ALOUD.isActive()", "READ_ALOUD.readerOpen()",
                       "AudiobookSession::instance().isPlaying()", "audiocore::nowPlayingCard(nowPlayingFacts())"):
            self.assertIn(source, PANEL)

    def test_narration_intercepts_controls(self):
        block = PANEL.split("if (readAloudShown) {", 1)[1].split("auto& audiobook", 1)[0]
        for action in ("Request::Back", "Request::Forward", "READ_ALOUD.stop()",
                       "READ_ALOUD.toggle()", "Request::Start", "return;"):
            self.assertIn(action, block)
        self.assertNotIn("audiobook.togglePlayback()", block)

    def test_player_stops_speech_before_claiming_audio(self):
        enter = PLAYER.split("void AudiobookActivity::onEnter()", 1)[1].split("}", 1)[0]
        self.assertIn("READ_ALOUD.stop()", enter)
        self.assertIn("READ_ALOUD.tasksStuck()", enter)
        self.assertIn("AUDIO_OWNER.claim(audiocore::AudioUser::Audiobook)", PLAYER + SESSION)

    def test_recent_order_only_changes_on_user_activity(self):
        store = (ROOT / "src/RecentBooksStore.cpp").read_text("utf8")
        home = (ROOT / "src/activities/home/HomeActivity.cpp").read_text("utf8")
        self.assertIn("std::rotate(recentBooks.begin(), it, it + 1)", store)
        self.assertIn("RECENT_BOOKS.addBook(path,title,author,coverBitmap)", PLAYER)
        self.assertIn("if (isPlaying()) addToRecents()", SESSION)
        self.assertNotIn("addToRecents()", SESSION.split("bool AudiobookSession::tick()",1)[1].split("void AudiobookSession::release",1)[0])
        self.assertIn("if (front != previousFront) selectedHomeCardPath.clear()", home)
        self.assertIn("if (!player.featureEnabled()) continue", home)

    def test_stop_can_clean_the_menu_or_reader(self):
        for file in ("UiListActivity", "reader/EpubReaderActivity"):
            source = (ROOT / ("src/activities/" + file + ".cpp")).read_text("utf8")
            self.assertIn("READ_ALOUD.consumeListClean()", source)
        session = (ROOT / "src/audio/ReadAloudSession.h").read_text("utf8")
        self.assertIn("listClean_.exchange(false)", session)

    def test_one_based_chapters(self):
        self.assertIn("currentChapter() > 1", PANEL)
        self.assertIn("currentChapter() < audiobook.chapterCount()", PANEL)

    def test_reconnect_timeout_pauses_before_speaker_selection(self):
        timeout = SESSION.split("millis() - recoveryStarted >= 10000UL", 1)[1].split("}", 1)[0]
        self.assertLess(timeout.index("cancelAudioRouteChange()"), timeout.index("deferSpeakerRecovery()"))
        self.assertNotIn("play(", timeout)


if __name__ == "__main__":
    unittest.main()
