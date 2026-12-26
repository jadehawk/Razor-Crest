#include "StatusBarSettingsActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "SettingLabels.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace fui = freeink::ui;
using namespace reader_status_bar;

namespace {
constexpr StrId positions[] = {StrId::STR_STATE_OFF,      StrId::STR_SB_TOP_LEFT,    StrId::STR_SB_TOP_CENTER,
                               StrId::STR_SB_TOP_RIGHT,   StrId::STR_SB_BOTTOM_LEFT, StrId::STR_SB_BOTTOM_CENTER,
                               StrId::STR_SB_BOTTOM_RIGHT};
constexpr StrId edges[] = {StrId::STR_STATE_OFF, StrId::STR_TOP, StrId::STR_BOTTOM};
constexpr StrId thicknesses[] = {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM,
                                 StrId::STR_PROGRESS_BAR_THICK};
constexpr StrId presets[] = {StrId::STR_SB_CLASSIC, StrId::STR_SB_BALANCED,  StrId::STR_SB_DETAILED,
                             StrId::STR_SB_MINIMAL, StrId::STR_SB_IMMERSIVE, StrId::STR_SB_CUSTOM};
constexpr StrId fonts[] = {StrId::STR_SB_SMALL, StrId::STR_SB_MEDIUM, StrId::STR_SB_LARGE};
constexpr StrId separators[] = {StrId::STR_NONE_OPT, StrId::STR_SB_DOT, StrId::STR_SB_LINE};
constexpr StrId overflow[] = {StrId::STR_SB_TRUNCATE, StrId::STR_SB_WRAP};
constexpr StrId xtcModes[] = {StrId::STR_HIDE, StrId::STR_BOTTOM, StrId::STR_TOP, StrId::STR_SB_BOTH};
constexpr StrId pageNames[] = {StrId::STR_CUSTOMISE_STATUS_BAR, StrId::STR_SB_PROGRESS_BARS, StrId::STR_SB_BOOK_CHAPTER,
                               StrId::STR_SB_STATISTICS,        StrId::STR_SB_DEVICE,        StrId::STR_SB_APPEARANCE};

constexpr int previewPadding = 12;
constexpr int previewBody = 35;
}  // namespace

StatusBarSettingsActivity::StatusBarSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("StatusBarSettings", renderer, mappedInput) {}

void StatusBarSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  sanitize(SETTINGS.readerStatusBar);
  page = Page::Root;
  rebuildRows();
}

bool StatusBarSettingsActivity::rowItem(Row row, Item& item) {
  if (row < Row::Battery || row > Row::BookTime) return false;
  item = static_cast<Item>(static_cast<uint8_t>(row) - static_cast<uint8_t>(Row::Battery));
  return true;
}

void StatusBarSettingsActivity::rebuildRows() {
  static constexpr RowDef root[] = {{Row::Preset, StrId::STR_SB_PRESET},
                                    {Row::TopText, StrId::STR_SB_TOP_BAR},
                                    {Row::BottomText, StrId::STR_SB_BOTTOM_BAR},
                                    {Row::Progress, StrId::STR_SB_PROGRESS_BARS},
                                    {Row::Book, StrId::STR_SB_BOOK_CHAPTER},
                                    {Row::Statistics, StrId::STR_SB_STATISTICS},
                                    {Row::Device, StrId::STR_SB_DEVICE},
                                    {Row::Appearance, StrId::STR_SB_APPEARANCE},
                                    {Row::Reset, StrId::STR_SB_RESET}};
  static constexpr RowDef progress[] = {{Row::BookBar, StrId::STR_SB_BOOK_PROGRESS},
                                        {Row::BookThickness, StrId::STR_SB_BOOK_THICKNESS},
                                        {Row::BookOffset, StrId::STR_SB_BOOK_OFFSET},
                                        {Row::ChapterMarks, StrId::STR_SB_CHAPTER_MARKERS},
                                        {Row::ChapterMarkerWidth, StrId::STR_SB_CHAPTER_MARKER_WIDTH},
                                        {Row::ChapterBar, StrId::STR_SB_CHAPTER_PROGRESS},
                                        {Row::ChapterThickness, StrId::STR_SB_CHAPTER_THICKNESS},
                                        {Row::ChapterOffset, StrId::STR_SB_CHAPTER_OFFSET},
                                        {Row::Reset, StrId::STR_SB_RESET_SECTION}};
  static constexpr RowDef book[] = {{Row::BookTitle, StrId::STR_SB_BOOK_TITLE},
                                    {Row::ChapterTitle, StrId::STR_SB_CHAPTER_TITLE},
                                    {Row::PageNumbers, StrId::STR_SB_PAGE_NUMBERS},
                                    {Row::BookPercent, StrId::STR_BOOK_PROGRESS_PERCENTAGE},
                                    {Row::ChapterPercent, StrId::STR_SB_CHAPTER_PERCENT},
                                    {Row::ChapterNumber, StrId::STR_SB_CHAPTER_NUMBER},
                                    {Row::Reset, StrId::STR_SB_RESET_SECTION}};
  static constexpr RowDef statistics[] = {{Row::SessionPages, StrId::STR_SB_SESSION_PAGES},
                                          {Row::ParagraphPages, StrId::STR_SB_PARAGRAPH_PAGES},
                                          {Row::ChapterTime, StrId::STR_SB_CHAPTER_TIME},
                                          {Row::BookTime, StrId::STR_SB_BOOK_TIME},
                                          {Row::Reset, StrId::STR_SB_RESET_SECTION}};
  static constexpr RowDef device[] = {
      {Row::Battery, StrId::STR_BATTERY}, {Row::Clock, StrId::STR_CLOCK}, {Row::Reset, StrId::STR_SB_RESET_SECTION}};
  static constexpr RowDef appearance[] = {{Row::FontSize, StrId::STR_SB_FONT_SIZE},
                                          {Row::TopTextOffset, StrId::STR_SB_TOP_TEXT_OFFSET},
                                          {Row::BottomTextOffset, StrId::STR_SB_BOTTOM_TEXT_OFFSET},
                                          {Row::Separator, StrId::STR_SB_SEPARATOR},
                                          {Row::TitleOverflow, StrId::STR_SB_TITLE_OVERFLOW},
                                          {Row::XtcMode, StrId::STR_XTC_STATUS_BAR},
                                          {Row::Reset, StrId::STR_SB_RESET_SECTION}};
  const RowDef* defs = nullptr;
  size_t count = 0;
  const auto use = [&](const auto& rows) {
    defs = rows;
    count = std::size(rows);
  };
  switch (page) {
    case Page::Root:
      use(root);
      break;
    case Page::Progress:
      use(progress);
      break;
    case Page::Book:
      use(book);
      break;
    case Page::Statistics:
      use(statistics);
      break;
    case Page::Device:
      use(device);
      break;
    case Page::Appearance:
      use(appearance);
      break;
  }
  visibleItemCount = 0;
  for (size_t i = 0; i < count && visibleItemCount < MAX_ROWS; ++i) {
    if (defs[i].row == Row::Clock && !halClock.isAvailable()) continue;
    const int index = visibleItemCount++;
    rowIds_[index] = defs[i].row;
    auto& row = rowItems_[index];
    row = {};
    row.label = I18N.get(defs[i].label);
    row.actionValue = static_cast<int16_t>(index);
    if (page == Page::Root) {
      if (defs[i].row == Row::Preset) row.sectionHeading = tr(STR_LAYOUT);
      if (defs[i].row == Row::Progress) row.sectionHeading = tr(STR_SB_CUSTOMIZE);
      if (defs[i].row == Row::Reset) row.sectionHeading = tr(STR_SB_DEFAULTS);
      row.bold = defs[i].row >= Row::Progress && defs[i].row <= Row::Appearance;
    } else if (page == Page::Progress) {
      if (defs[i].row == Row::BookBar) row.sectionHeading = tr(STR_BOOK);
      if (defs[i].row == Row::ChapterBar) row.sectionHeading = tr(STR_CHAPTER);
    }
  }
}

const char* StatusBarSettingsActivity::headerTitle() const { return I18N.get(pageNames[static_cast<int>(page)]); }

bool StatusBarSettingsActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void StatusBarSettingsActivity::openPage(Page next) {
  // The interaction table indexes a different row array after this transition.
  RenderLock lock(*this);
  closeRouting();
  app.clearTapFlash();
  if (page == Page::Root) rootSelection = nav.selected;
  page = next;
  rebuildRows();
  nav.reset();
  if (page == Page::Root) nav.requestSelection(rootSelection);
  requestUpdate();
}

void StatusBarSettingsActivity::onBackButton() {
  if (page == Page::Root)
    finish();
  else
    openPage(Page::Root);
}

void StatusBarSettingsActivity::saveCustom() {
  SETTINGS.readerStatusBar.preset = Preset::Custom;
  SETTINGS.saveToFile();
  requestUpdate();
}

void StatusBarSettingsActivity::choosePosition(Row, StrId label, Item item) {
  const int current = static_cast<int>(SETTINGS.readerStatusBar.position(item));
  optionPopup.show(label, positions, std::size(positions), current, [this, item](int value) {
    SETTINGS.readerStatusBar.set(item, static_cast<Position>(value));
    saveCustom();
  });
}

void StatusBarSettingsActivity::resetSection() {
  auto& config = SETTINGS.readerStatusBar;
  const auto defaults = presetConfig(Preset::Classic);
  switch (page) {
    case Page::Root: {
      const bool enabled = config.enabled;
      config = defaults;
      config.enabled = enabled;
    }
      SETTINGS.xtcStatusBarMode = CrossPointSettings::XTC_STATUS_BAR_HIDE;
      SETTINGS.saveToFile();
      requestUpdate();
      return;
    case Page::Progress:
      config.bookProgress = defaults.bookProgress;
      config.chapterProgress = defaults.chapterProgress;
      config.chapterMarkers = defaults.chapterMarkers;
      config.chapterMarkerWidth = defaults.chapterMarkerWidth;
      break;
    case Page::Appearance:
      config.fontSize = defaults.fontSize;
      config.topTextOffset = defaults.topTextOffset;
      config.bottomTextOffset = defaults.bottomTextOffset;
      config.separator = defaults.separator;
      config.titleOverflow = defaults.titleOverflow;
      SETTINGS.xtcStatusBarMode = CrossPointSettings::XTC_STATUS_BAR_HIDE;
      break;
    default:
      for (int i = 0; i < visibleItemCount; ++i) {
        Item item;
        if (rowItem(rowIds_[i], item)) config.set(item, defaults.position(item));
      }
      break;
  }
  saveCustom();
}

void StatusBarSettingsActivity::activateIndex(int index) {
  if (optionPopup.isActive() || index < 0 || index >= visibleItemCount) return;
  nav.selected = index;
  app.clearTapFlash();
  const Row row = rowIds_[index];
  auto& config = SETTINGS.readerStatusBar;
  Item item;
  if (rowItem(row, item)) {
    // Native radio-choice modal: seven options with current selection highlighted.
    static constexpr StrId labels[] = {StrId::STR_BATTERY,
                                       StrId::STR_CLOCK,
                                       StrId::STR_SB_BOOK_TITLE,
                                       StrId::STR_SB_CHAPTER_TITLE,
                                       StrId::STR_SB_PAGE_NUMBERS,
                                       StrId::STR_BOOK_PROGRESS_PERCENTAGE,
                                       StrId::STR_SB_CHAPTER_PERCENT,
                                       StrId::STR_SB_CHAPTER_NUMBER,
                                       StrId::STR_SB_SESSION_PAGES,
                                       StrId::STR_SB_PARAGRAPH_PAGES,
                                       StrId::STR_SB_CHAPTER_TIME,
                                       StrId::STR_SB_BOOK_TIME};
    choosePosition(row, labels[static_cast<int>(item)], item);
    requestUpdate();
    return;
  }
  auto choose = [this](StrId label, const StrId* options, int count, int current, auto set) {
    optionPopup.show(label, options, count, current, [this, set](int value) {
      set(value);
      saveCustom();
    });
  };
  switch (row) {
    case Row::Preset:
      optionPopup.show(StrId::STR_SB_PRESET, presets, 5,
                       config.preset == Preset::Custom ? 0 : static_cast<int>(config.preset), [this](int value) {
                         const bool enabled = SETTINGS.readerStatusBar.enabled;
                         SETTINGS.readerStatusBar = presetConfig(static_cast<Preset>(value));
                         SETTINGS.readerStatusBar.enabled = enabled;
                         SETTINGS.saveToFile();
                         requestUpdate();
                       });
      break;
    case Row::TopText:
      config.topText = !config.topText;
      saveCustom();
      break;
    case Row::BottomText:
      config.bottomText = !config.bottomText;
      saveCustom();
      break;
    case Row::Progress:
      openPage(Page::Progress);
      return;
    case Row::Book:
      openPage(Page::Book);
      return;
    case Row::Statistics:
      openPage(Page::Statistics);
      return;
    case Row::Device:
      openPage(Page::Device);
      return;
    case Row::Appearance:
      openPage(Page::Appearance);
      return;
    case Row::BookBar:
      choose(StrId::STR_SB_BOOK_PROGRESS, edges, 3, static_cast<int>(config.bookProgress.edge),
             [](int v) { SETTINGS.readerStatusBar.bookProgress.edge = static_cast<Edge>(v); });
      break;
    case Row::ChapterBar:
      choose(StrId::STR_SB_CHAPTER_PROGRESS, edges, 3, static_cast<int>(config.chapterProgress.edge),
             [](int v) { SETTINGS.readerStatusBar.chapterProgress.edge = static_cast<Edge>(v); });
      break;
    case Row::BookThickness:
      choose(StrId::STR_SB_BOOK_THICKNESS, thicknesses, 3, config.bookProgress.thickness,
             [](int v) { SETTINGS.readerStatusBar.bookProgress.thickness = v; });
      break;
    case Row::ChapterThickness:
      choose(StrId::STR_SB_CHAPTER_THICKNESS, thicknesses, 3, config.chapterProgress.thickness,
             [](int v) { SETTINGS.readerStatusBar.chapterProgress.thickness = v; });
      break;
    case Row::BookOffset:
    case Row::ChapterOffset: {
      const bool book = row == Row::BookOffset;
      const auto label = book ? StrId::STR_SB_BOOK_OFFSET : StrId::STR_SB_CHAPTER_OFFSET;
      const auto& progress = book ? config.bookProgress : config.chapterProgress;
      optionPopup.show(I18N.get(label), progressOffsetLabels, std::size(progressOffsetLabels),
                       progress.offset + maxProgressOffset, [this, book](int v) {
                         auto& bar = SETTINGS.readerStatusBar;
                         (book ? bar.bookProgress : bar.chapterProgress).offset = v - maxProgressOffset;
                         saveCustom();
                       });
      break;
    }
    case Row::ChapterMarkerWidth:
      optionPopup.show(I18N.get(StrId::STR_SB_CHAPTER_MARKER_WIDTH), chapterMarkerWidthLabels,
                       std::size(chapterMarkerWidthLabels), config.chapterMarkerWidth - 1, [this](int v) {
                         SETTINGS.readerStatusBar.chapterMarkerWidth = v + 1;
                         saveCustom();
                       });
      break;
    case Row::ChapterMarks:
      config.chapterMarkers = !config.chapterMarkers;
      saveCustom();
      break;
    case Row::FontSize:
      choose(StrId::STR_SB_FONT_SIZE, fonts, 3, config.fontSize, [](int v) { SETTINGS.readerStatusBar.fontSize = v; });
      break;
    case Row::TopTextOffset:
    case Row::BottomTextOffset: {
      const bool top = row == Row::TopTextOffset;
      const auto label = top ? StrId::STR_SB_TOP_TEXT_OFFSET : StrId::STR_SB_BOTTOM_TEXT_OFFSET;
      optionPopup.show(I18N.get(label), textOffsetLabels, std::size(textOffsetLabels),
                       textOffsetIndex(top ? config.topTextOffset : config.bottomTextOffset), [this, top](int v) {
                         auto& bar = SETTINGS.readerStatusBar;
                         (top ? bar.topTextOffset : bar.bottomTextOffset) = textOffsetFromIndex(v);
                         saveCustom();
                       });
      break;
    }
    case Row::Separator:
      choose(StrId::STR_SB_SEPARATOR, separators, 3, static_cast<int>(config.separator),
             [](int v) { SETTINGS.readerStatusBar.separator = static_cast<Separator>(v); });
      break;
    case Row::TitleOverflow:
      choose(StrId::STR_SB_TITLE_OVERFLOW, overflow, 2, static_cast<int>(config.titleOverflow),
             [](int v) { SETTINGS.readerStatusBar.titleOverflow = static_cast<TitleOverflow>(v); });
      break;
    case Row::XtcMode:
      optionPopup.show(StrId::STR_XTC_STATUS_BAR, xtcModes, 4, SETTINGS.xtcStatusBarMode, [this](int v) {
        SETTINGS.xtcStatusBarMode = v;
        SETTINGS.saveToFile();
        requestUpdate();
      });
      break;
    case Row::Reset: {
      constexpr StrId confirmation[] = {StrId::STR_CANCEL, StrId::STR_CONFIRM};
      optionPopup.show(page == Page::Root ? StrId::STR_SB_RESET : StrId::STR_SB_RESET_SECTION, confirmation, 2, 0,
                       [this](int value) {
                         if (value == 1) resetSection();
                       });
      break;
    }
    default:
      break;
  }
  requestUpdate();
}

const char* StatusBarSettingsActivity::rowValue(Row row, int index) {
  const auto& config = SETTINGS.readerStatusBar;
  Item item;
  if (rowItem(row, item)) return I18N.get(positions[static_cast<int>(config.position(item))]);
  const auto countItems = [&](Item start, Item end) {
    int count = 0;
    for (int i = static_cast<int>(start); i <= static_cast<int>(end); ++i) {
      const auto current = static_cast<Item>(i);
      if (available(current, true, halClock.isAvailable()) && config.position(current) != Position::Off) ++count;
    }
    snprintf(rowCounts_[index], sizeof(rowCounts_[index]), "%d", count);
    return rowCounts_[index];
  };
  switch (row) {
    case Row::Preset:
      return I18N.get(presets[static_cast<int>(config.preset)]);
    case Row::Progress:
      snprintf(rowCounts_[index], sizeof(rowCounts_[index]), "%d",
               (config.bookProgress.edge != Edge::Off) + (config.chapterProgress.edge != Edge::Off));
      return rowCounts_[index];
    case Row::Book:
      return countItems(Item::BookTitle, Item::ChapterNumber);
    case Row::Statistics:
      return countItems(Item::SessionPages, Item::BookTime);
    case Row::Device:
      return countItems(Item::Battery, Item::Clock);
    case Row::Appearance:
      return ">";
    case Row::BookBar:
      return I18N.get(edges[static_cast<int>(config.bookProgress.edge)]);
    case Row::ChapterBar:
      return I18N.get(edges[static_cast<int>(config.chapterProgress.edge)]);
    case Row::BookThickness:
      return I18N.get(thicknesses[config.bookProgress.thickness]);
    case Row::ChapterThickness:
      return I18N.get(thicknesses[config.chapterProgress.thickness]);
    case Row::ChapterMarkerWidth:
      return chapterMarkerWidthLabels[config.chapterMarkerWidth - 1];
    case Row::BookOffset:
      return progressOffsetLabels[config.bookProgress.offset + maxProgressOffset];
    case Row::ChapterOffset:
      return progressOffsetLabels[config.chapterProgress.offset + maxProgressOffset];
    case Row::FontSize:
      return I18N.get(fonts[config.fontSize]);
    case Row::TopTextOffset:
      return textOffsetLabels[textOffsetIndex(config.topTextOffset)];
    case Row::BottomTextOffset:
      return textOffsetLabels[textOffsetIndex(config.bottomTextOffset)];
    case Row::Separator:
      return I18N.get(separators[static_cast<int>(config.separator)]);
    case Row::TitleOverflow:
      return I18N.get(overflow[static_cast<int>(config.titleOverflow)]);
    case Row::XtcMode:
      return I18N.get(xtcModes[std::min<int>(SETTINGS.xtcStatusBarMode, 3)]);
    default:
      return nullptr;
  }
}

int StatusBarSettingsActivity::footerStatusHeight() const {
  const auto& config = SETTINGS.readerStatusBar;
  const int bands = BaseTheme::readerStatusBarHeight(renderer, config, Edge::Top, true) +
                    BaseTheme::readerStatusBarHeight(renderer, config, Edge::Bottom, true);
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  return bands + top + bottom + previewBody + previewPadding * 2 + renderer.getLineHeight(UI_10_FONT_ID);
}

void StatusBarSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 12,
                                                static_cast<int16_t>(metrics.buttonHintsHeight + footerStatusHeight()),
                                                12});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const auto& config = SETTINGS.readerStatusBar;
  for (int i = 0; i < visibleItemCount; ++i) {
    auto& row = rowItems_[i];
    row.value = rowValue(rowIds_[i], i);
    row.toggle = false;
    if (rowIds_[i] == Row::TopText)
      GUI.setCheckboxRow(row, config.topText);
    else if (rowIds_[i] == Row::BottomText)
      GUI.setCheckboxRow(row, config.bottomText);
    else if (rowIds_[i] == Row::ChapterMarks)
      GUI.setCheckboxRow(row, config.chapterMarkers);
  }
  fui::ListProps props;
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(visibleItemCount);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.rowInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  props.sectionGap = 12;

  syncListViewport(screen, props);
  screen.list(props);
}

void StatusBarSettingsActivity::renderOverlay() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto area = UITheme::getContentArea(renderer);
  const int previewH = footerStatusHeight();
  const int bottom = std::min(area.y + area.height, renderer.getScreenHeight() - metrics.buttonHintsHeight);
  const int labelY = bottom - previewH;
  const int labelH = renderer.getLineHeight(UI_10_FONT_ID);
  const int frameX = area.x + previewPadding;
  const int frameW = area.width - previewPadding * 2;
  const int frameY = labelY + labelH + 4;
  const int frameH = bottom - frameY - 6;
  if (frameW <= 4 || frameH <= 4) return;
  renderer.fillRect(frameX, labelY, frameW, bottom - labelY, false);
  renderer.drawCenteredText(UI_10_FONT_ID, labelY, tr(STR_PREVIEW));
  renderer.drawRoundedRect(frameX, frameY, frameW, frameH, 1, 5, true);
  // Outline the active settings section as well as the separate preview.
  const int listY = metrics.topPadding + metrics.headerHeight + 2;
  if (labelY > listY + 4) renderer.drawRoundedRect(frameX, listY, frameW, labelY - listY - 4, 1, 5, true);

  Data data;
  data.bookTitle = tr(STR_EXAMPLE_BOOK);
  data.chapterTitle = tr(STR_EXAMPLE_CHAPTER);
  data.page = 8;
  data.pages = 32;
  data.bookPercent = 65;
  data.chapterPercent = 25;
  data.chapterNumber = 8;
  data.chapterCount = 21;
  data.sessionPages = 24;
  data.paragraphPages = 1;
  data.chapterMinutes = 12;
  data.bookMinutes = 125;
  constexpr uint16_t marks[] = {100, 240, 380, 510, 750, 900};
  data.chapterMarks = marks;
  data.chapterMarkCount = std::size(marks);
  const Rect preview{frameX + 3, frameY + 3, frameW - 6, frameH - 6};
  GUI.drawReaderStatusBar(renderer, SETTINGS.readerStatusBar, data, preview);
  int top, right, bottomInset, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottomInset, &left);
  const int textY =
      preview.y + top + BaseTheme::readerStatusBarHeight(renderer, SETTINGS.readerStatusBar, Edge::Top, true) + 5;
  const int textBottom = preview.y + preview.height - bottomInset -
                         BaseTheme::readerStatusBarHeight(renderer, SETTINGS.readerStatusBar, Edge::Bottom, true);
  for (int y = textY; y + 2 < textBottom - 3; y += 8)
    renderer.fillRect(preview.x + 10, y, std::max(0, preview.width - (y + 8 >= textBottom ? 60 : 20)), 2, true);
}

void StatusBarSettingsActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
