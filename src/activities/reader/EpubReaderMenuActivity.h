#pragma once
#include <Epub.h>
#include <I18n.h>

#include <atomic>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

class EpubReaderMenuActivity final : public UiListActivity {
 public:
  // Menu actions available from the reader menu.
  enum class MenuAction {
    SELECT_CHAPTER,
    FOOTNOTES,
    TEXT_SETTINGS,
    DECORATORS,
    NIGHT_MODE,
    FRONTLIGHT,
    BLUETOOTH,
    GO_TO_PERCENT,
    AUTO_PAGE_TURN,
    ROTATE_SCREEN,
    BOOKMARKS,
    SAVE_CLIPPING,
    VIEW_CLIPPINGS,
    TOGGLE_BOOKMARK,
    SCREENSHOT,
    DISPLAY_QR,
    GO_HOME,
    SYNC,
    DELETE_CACHE,
    DICTIONARY,
    STATUS_BAR_TOGGLE,
    STATUS_BAR_SETTINGS
#if CROSSPOINT_TTS
    ,
    READ_ALOUD_PANEL,
    READ_ALONG_PANEL,
    READ_ALOUD_GO_TO_POSITION
#endif
  };

  struct MenuItem {
    MenuAction action;
    StrId labelId;
  };

#if CROSSPOINT_TTS
  // What the read-aloud rows depend on.
  struct ReadAloudState {
    bool active = false;
    bool following = true;
    bool paused = false;
  };
#endif

  static void toggleBluetooth();
  static void buildMenuItems(std::vector<MenuItem>& items, bool hasFootnotes, bool hasBookmarks, bool hasClippings);
#if CROSSPOINT_TTS
  // As above, plus the read-aloud rows: "Go to reading position" only while reading and not following.
  static void buildMenuItems(std::vector<MenuItem>& items, bool hasFootnotes, bool hasBookmarks, bool hasClippings,
                             ReadAloudState readAloud);
  // What the read-aloud rows' values depend on, as ROWS_ bits. Main loop (the service's step).
  static constexpr uint8_t ROWS_OPEN = 1;  // a session is open
  static constexpr uint8_t ROWS_NARRATION = 2;
  static constexpr uint8_t ROWS_PAUSED = 4;
  static constexpr uint8_t ROWS_STARTING = 8;
  static uint8_t readAloudRowsKey();
  // The value of the panel row `row` for `key`: the state of a session of that row's feature, or "".
  static const char* readAloudRowValue(MenuAction row, uint8_t key);
#endif

  explicit EpubReaderMenuActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const std::string& title,
                                  const int currentPage, const int totalPages, const int bookProgressPercent,
                                  const uint8_t currentOrientation, const bool hasFootnotes, bool hasBookmarks,
                                  bool hasClippings, MenuAction& selectedAction
#if CROSSPOINT_TTS
                                  ,
                                  ReadAloudState readAloud
#endif
  );

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override;
  bool acceptsRemoteInput() const override { return routingReady(); }

 private:
  // Row storage: menuItems is at most MAX_MENU_ITEMS, so a
  // fixed-capacity array avoids any heap allocation for the row list. Labels
  // are set once in the constructor (buildMenuRowItems()); buildScreen()
  // only refreshes rows whose values reflect live state.
#if CROSSPOINT_TTS
  static constexpr size_t MAX_MENU_ITEMS = 22 + 3;  // + the three read-aloud rows
#else
  static constexpr size_t MAX_MENU_ITEMS = 22;
#endif
  freeink::ui::ListItem menuRowItems[MAX_MENU_ITEMS]{};
  void buildMenuRowItems();

  int listCount() const override { return static_cast<int>(menuItems.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  // Popup input runs before any button or touch handling.
  bool handleCustomInput() override;
  // Back closes on RELEASE and Confirm activates on RELEASE; everything else
  // (row navigation, page jumps) falls through to the base handler.
  bool handleButtons() override;
  // Header via GUI.drawHeader inside the safe area for the battery indicator.
  void drawChrome() override;

  void closeCancelled();

  // Fixed menu layout
  std::vector<MenuItem> menuItems;
  MenuAction& selectedAction;

  OptionPopup optionPopup;
  std::string title = "Reader Menu";
  uint8_t pendingOrientation = 0;
  uint8_t selectedPageTurnOption = 0;
  std::vector<StrId> orientationLabels = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_INVERTED,
                                          StrId::STR_LANDSCAPE_CCW, StrId::STR_AUTO_ROTATION};
  const std::vector<const char*> pageTurnLabels = {I18N.get(StrId::STR_STATE_OFF), "1", "3", "6", "12"};
  int currentPage = 0;
  int totalPages = 0;
  int bookProgressPercent = 0;
#if CROSSPOINT_TTS
  // Reading goes on under the menu: the loop updates this from readAloudRowsKey(), the render task draws the
  // read-aloud rows' values from it.
  std::atomic<uint8_t> readAloudKey{0};
#endif
};
