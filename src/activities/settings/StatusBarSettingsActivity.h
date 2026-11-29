#pragma once

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "components/ReaderStatusBar.h"

class StatusBarSettingsActivity final : public UiListActivity {
 public:
  explicit StatusBarSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void render(RenderLock&& lock) override;

 private:
  enum class Page : uint8_t { Root, Progress, Book, Statistics, Device, Appearance };
  enum class Row : uint8_t {
    Preset,
    TopText,
    BottomText,
    Progress,
    Book,
    Statistics,
    Device,
    Appearance,
    Reset,
    BookBar,
    ChapterBar,
    BookThickness,
    BookOffset,
    ChapterThickness,
    ChapterOffset,
    ChapterMarks,
    ChapterMarkerWidth,
    Battery,
    Clock,
    BookTitle,
    ChapterTitle,
    PageNumbers,
    BookPercent,
    ChapterPercent,
    ChapterNumber,
    SessionPages,
    ParagraphPages,
    ChapterTime,
    BookTime,
    FontSize,
    TopTextOffset,
    BottomTextOffset,
    Separator,
    TitleOverflow,
    XtcMode
  };
  struct RowDef {
    Row row;
    StrId label;
  };
  static constexpr int MAX_ROWS = 9;

  OptionPopup optionPopup;
  Page page = Page::Root;
  int rootSelection = 0;
  int visibleItemCount = 0;
  Row rowIds_[MAX_ROWS]{};
  freeink::ui::ListItem rowItems_[MAX_ROWS]{};
  char rowCounts_[MAX_ROWS][16]{};

  int listCount() const override { return visibleItemCount; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void onBackButton() override;
  const char* headerTitle() const override;
  int footerStatusHeight() const override;
  void renderOverlay() override;

  void rebuildRows();
  void openPage(Page next);
  const char* rowValue(Row row, int index);
  void saveCustom();
  void resetSection();
  void choosePosition(Row row, StrId label, reader_status_bar::Item item);
  static bool rowItem(Row row, reader_status_bar::Item& item);
};
