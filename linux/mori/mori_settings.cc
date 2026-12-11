#include "chrome/browser/ui/views/mori/mori_settings.h"
#include "chrome/browser/ui/views/mori/mori_typography.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "base/callback_list.h"
#include "build/build_config.h"

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/case_conversion.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_multi_source_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/prefs/session_startup_pref.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "chrome/browser/shell_integration.h"
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/mori/mori_assistant.h"
#include "chrome/browser/ui/views/mori/mori_boosts.h"
#include "chrome/browser/ui/views/mori/mori_codex.h"
#include "chrome/browser/ui/views/mori/mori_command_ids.h"
#include "chrome/browser/ui/views/mori/mori_icons.h"
#include "chrome/browser/ui/views/mori/mori_import.h"
#include "chrome/browser/ui/views/mori/mori_layout.h"
#include "chrome/browser/ui/views/mori/mori_little.h"
#include "chrome/browser/ui/views/mori/mori_overlay.h"
#include "chrome/browser/ui/views/mori/mori_picture_in_picture.h"
#include "chrome/browser/ui/views/mori/mori_sidebar.h"
#include "chrome/browser/ui/views/mori/mori_style.h"
#include "chrome/browser/ui/views/mori/mori_sync.h"
#include "chrome/browser/ui/views/mori/mori_tab_list.h"
#include "chrome/browser/ui/views/mori/mori_themes.h"
#include "chrome/common/pref_names.h"
#include "components/content_settings/core/browser/cookie_settings.h"
#include "components/content_settings/core/common/pref_names.h"
#include "components/password_manager/core/common/password_manager_pref_names.h"
#include "components/performance_manager/public/user_tuning/prefs.h"
#include "components/prefs/pref_service.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_data.h"
#include "components/search_engines/template_url_service.h"
#include "components/version_info/version_info.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkPoint.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/class_property.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/l10n/time_format.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/controls/webview/webview.h"

#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace mori {
namespace {

// Mori's sizes (settings.rs).
constexpr int kHeaderHeight = 56;
constexpr int kRailWidth = 200;
constexpr int kContentMaxWidth = 620;
constexpr int kLabelWidth = 150;
constexpr int kMaxSegments = 4;

enum class Category {
  kGeneral,
  kAppearance,
  kTabs,
  kProfiles,
  kSync,
  kSites,
  kPrivacy,
  kPasswords,
  kAssistant,
  kImport,
  kAbout,
};

struct CategoryInfo {
  Category category;
  const char16_t* label;
  const char* icon;
  const char16_t* keywords;
};

constexpr CategoryInfo kCategories[] = {
    {Category::kGeneral, u"General", "settings",
     u"default browser search engine suggestions startup links little mori"},
    {Category::kAppearance, u"Appearance", "palette",
     u"theme gradient light dark system colors wash edges minimal rounded "
     u"adaptive"},
    {Category::kTabs, u"Tabs", "app-window",
     u"sidebar previews hover idle tabs archive memory saver sleep video picture in picture "
     u"pip"},
    {Category::kProfiles, u"Profiles", "users",
     u"manage profiles spaces windows switch create"},
    {Category::kSync, u"Sync", "rotate-cw", u"server devices encryption"},
    {Category::kSites, u"Sites", "globe",
     u"boosts permissions cookies camera microphone"},
    {Category::kPrivacy, u"Privacy", "shield",
     u"history browsing data tracking"},
    {Category::kPasswords, u"Passwords", "key-round",
     u"autofill credentials passkeys"},
    {Category::kAssistant, u"Assistant", "sparkles", u"codex ai"},
    {Category::kImport, u"Import", "import", u"firefox arc zen"},
    {Category::kAbout, u"About Mori", "info",
     u"version chromium all settings advanced extensions keyboard shortcuts"},
};

// Mori's ARCHIVE_OPTIONS (hours).
constexpr std::pair<int, const char16_t*> kArchiveOptions[] = {
    {0, u"Never"},   {12, u"12 hr"},   {24, u"1 day"},
    {72, u"3 days"}, {168, u"1 week"}, {720, u"30 days"},
};

// A label whose colour follows the theme: foreground or muted.
class ThemedLabel : public views::Label {
  METADATA_HEADER(ThemedLabel, views::Label)

 public:
  ThemedLabel(const std::u16string& text,
              bool muted,
              gfx::Font::Weight weight = gfx::Font::Weight::NORMAL)
      : views::Label(text), muted_(muted) {
    SetFontList(UiFont(weight));
    SetHorizontalAlignment(gfx::ALIGN_LEFT);
    SetAutoColorReadabilityEnabled(false);
  }
  void OnThemeChanged() override {
    views::Label::OnThemeChanged();
    SetEnabledColor(muted_ ? Muted(this) : Foreground(this, 0xD9));
  }

 private:
  bool muted_;
};

BEGIN_METADATA(ThemedLabel)
END_METADATA

// A clickable surface painted by `paint` (choices, toggles, buttons).
class PaintedButton : public views::Button {
  METADATA_HEADER(PaintedButton, views::Button)

 public:
  using Painter =
      base::RepeatingCallback<void(views::Button*, gfx::Canvas*, bool hovered)>;

  PaintedButton(PressedCallback callback,
                gfx::Size size,
                Painter painter,
                const std::u16string& name)
      : views::Button(std::move(callback)), painter_(std::move(painter)) {
    SetPreferredSize(size);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetTooltipText(name);
    GetViewAccessibility().SetName(name);
  }

  void PaintButtonContents(gfx::Canvas* canvas) override {
    painter_.Run(this, canvas,
                 GetState() == STATE_HOVERED || GetState() == STATE_PRESSED);
  }
  void StateChanged(ButtonState old_state) override { SchedulePaint(); }

 private:
  Painter painter_;
};

BEGIN_METADATA(PaintedButton)
END_METADATA

int TextWidth(const std::u16string& text) {
  return gfx::GetStringWidth(text, UiFont());
}

// Lays its children out in rows, wrapping (the choice pills).
class FlowView : public views::View {
  METADATA_HEADER(FlowView, views::View)

 public:
  explicit FlowView(int gap) : gap_(gap) {}

  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override {
    const int width = available_size.width().is_bounded()
                          ? available_size.width().value()
                          : 100000;
    return gfx::Size(std::min(width, NaturalWidth()), Arrange(width, nullptr));
  }

  void Layout(PassKey) override { Arrange(width(), this); }

 private:
  int NaturalWidth() const {
    int width = 0;
    for (const views::View* child : children()) {
      width += child->GetPreferredSize().width() + gap_;
    }
    return std::max(0, width - gap_);
  }

  // Returns the height; places the children when `self` is given.
  int Arrange(int width, FlowView* self) const {
    int x = 0;
    int y = 0;
    int row_height = 0;
    for (views::View* child : children()) {
      const gfx::Size size = child->GetPreferredSize();
      if (x > 0 && x + size.width() > width) {
        x = 0;
        y += row_height + gap_;
        row_height = 0;
      }
      if (self) {
        child->SetBoundsRect(gfx::Rect(gfx::Point(x, y), size));
      }
      x += size.width() + gap_;
      row_height = std::max(row_height, size.height());
    }
    return y + row_height;
  }

  int gap_;
};

BEGIN_METADATA(FlowView)
END_METADATA

// Centres one child at up to kContentMaxWidth, with Mori's padding.
class CenterColumn : public views::View {
  METADATA_HEADER(CenterColumn, views::View)

 public:
  // The column was rebuilt.
  void ContentsChanged() { PreferredSizeChanged(); }

  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override {
    const int width = available_size.width().is_bounded()
                          ? available_size.width().value()
                          : kContentMaxWidth + 56;
    return gfx::Size(
        width, children().empty()
                   ? 0
                   : children()[0]->GetHeightForWidth(ColumnWidth(width)) + 48);
  }

  void Layout(PassKey) override {
    if (children().empty()) {
      return;
    }
    const int column = ColumnWidth(width());
    children()[0]->SetBounds((width() - column) / 2, 24, column,
                             children()[0]->GetHeightForWidth(column));
  }

 private:
  static int ColumnWidth(int width) {
    return std::max(200, std::min(kContentMaxWidth, width - 56));
  }
};

BEGIN_METADATA(CenterColumn)
END_METADATA

// A settings card: Mori's rounded, bordered group of fields.
class Card : public views::View {
  METADATA_HEADER(Card, views::View)

 public:
  Card() {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(16), 12));
  }
  void OnPaintBackground(gfx::Canvas* canvas) override {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    gfx::RectF bounds(GetLocalBounds());
    flags.setColor(IsDark(this) ? SkColorSetA(SK_ColorWHITE, 0x08)
                                : SK_ColorWHITE);
    canvas->DrawRoundRect(bounds, 8, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1);
    flags.setColor(Foreground(this, 0x1A));
    bounds.Inset(0.5f);
    canvas->DrawRoundRect(bounds, 7.5f, flags);
  }
};

BEGIN_METADATA(Card)
END_METADATA

// The sheet over the page: header, rail, and the category's sections.
class SettingsPage : public views::View {
  METADATA_HEADER(SettingsPage, views::View)

 public:
  explicit SettingsPage(BrowserView* browser_view)
      : browser_view_(browser_view) {
    header_ = AddChildView(std::make_unique<views::BoxLayoutView>());
    header_->SetInsideBorderInsets(gfx::Insets::VH(0, 16));
    header_->SetBetweenChildSpacing(8);
    header_->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* title = header_->AddChildView(std::make_unique<ThemedLabel>(
        u"Settings", false, gfx::Font::Weight::SEMIBOLD));
    header_->SetFlexForView(title, 1);
    search_ = header_->AddChildView(std::make_unique<views::Textfield>());
    search_->SetPlaceholderText(u"Search settings");
    search_->GetViewAccessibility().SetName(u"Search settings");
    search_->SetPreferredSize(gfx::Size(240, 32));
    search_controller_ = std::make_unique<FieldController>(
        base::BindRepeating(&SettingsPage::Search, base::Unretained(this)));
    search_->SetController(search_controller_.get());

    rail_scroll_ = AddChildView(std::make_unique<views::ScrollView>());
    rail_scroll_->SetBackgroundColor(std::nullopt);
    rail_scroll_->SetHorizontalScrollBarMode(
        views::ScrollView::ScrollBarMode::kDisabled);
    rail_scroll_->SetVerticalScrollBarMode(
        views::ScrollView::ScrollBarMode::kHiddenButEnabled);
    rail_scroll_->ClipHeightTo(0, std::numeric_limits<int>::max());
    rail_ = rail_scroll_->SetContents(std::make_unique<views::BoxLayoutView>());
    rail_->SetOrientation(views::BoxLayout::Orientation::kVertical);
    rail_->SetInsideBorderInsets(gfx::Insets(12));
    rail_->SetBetweenChildSpacing(2);
    rail_->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kStretch);

    scroll_ = AddChildView(std::make_unique<views::ScrollView>());
    scroll_->SetBackgroundColor(std::nullopt);
    scroll_->SetHorizontalScrollBarMode(
        views::ScrollView::ScrollBarMode::kDisabled);
    scroll_->SetVerticalScrollBarMode(
        views::ScrollView::ScrollBarMode::kHiddenButEnabled);
    center_ = scroll_->SetContents(std::make_unique<CenterColumn>());
    // Sizes the column to the viewport's width and its own height.
    scroll_->ClipHeightTo(0, std::numeric_limits<int>::max());
  }

  void Open() {
    // The page is reused between visits. Recheck rather than retaining a
    // previous visit's result, and watch for asynchronous OS confirmation.
    CheckDefaultBrowser();
    default_browser_timer_.Start(FROM_HERE, base::Seconds(2), this,
                                 &SettingsPage::RefreshDefaultBrowser);
    auto* engines = TemplateURLServiceFactory::GetForProfile(profile());
    if (engines && !engines->loaded()) {
      engines_loaded_ = engines->RegisterOnLoadedCallback(base::BindOnce(
          &SettingsPage::SearchEnginesLoaded, weak_factory_.GetWeakPtr()));
      engines->Load();
    } else if (engines) {
      EnsureGoogleEngine(engines);
    }
    if (auto* state = tabs::VerticalTabStripStateController::From(browser())) {
      collapse_ = state->RegisterOnCollapseChanged(base::BindRepeating(
          [](base::WeakPtr<SettingsPage> page,
             tabs::VerticalTabStripCollapseState) {
            if (page && page->category_ == Category::kTabs) {
              page->PostRebuild();
            }
          },
          weak_factory_.GetWeakPtr()));
    }
    sync_status_ = AddSyncStatusCallback(
        profile(), base::BindRepeating(&SettingsPage::OnSyncStatus,
                                       weak_factory_.GetWeakPtr()));
    sync_key_shown_ = false;
    Rebuild();
  }

  void Close() {
    default_browser_timer_.Stop();
    sync_status_ = {};
    collapse_ = {};
    sync_key_shown_ = false;
  }

  // Opens on the Appearance category (the theme).
  void ShowAppearance() {
    search_->SetText(u"");
    filter_.clear();
    Pick(Category::kAppearance);
  }

  void OnBoundsChanged(const gfx::Rect& previous) override {
    if ((category_ == Category::kTabs &&
         sidebar_mode_ != GetSidebarMode(browser())) ||
        (previous.width() < 780) != (width() < 780) ||
        (previous.width() < 600) != (width() < 600)) {
      PostRebuild();
    }
  }

  int RailWidth() const { return width() < 780 ? 56 : kRailWidth; }

  void Layout(PassKey) override {
    header_->SetBounds(0, 0, width(), kHeaderHeight);
    rail_scroll_->SetBounds(0, kHeaderHeight, RailWidth(),
                            std::max(0, height() - kHeaderHeight));
    scroll_->SetBounds(RailWidth() + 1, kHeaderHeight + 1,
                       std::max(0, width() - RailWidth() - 1),
                       std::max(0, height() - kHeaderHeight - 1));
  }

  void OnPaintBackground(gfx::Canvas* canvas) override {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(IsDark(this) ? SkColorSetRGB(0x16, 0x16, 0x17)
                                : SkColorSetRGB(0xFA, 0xFA, 0xFA));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()),
                          PageRadius(browser_view_), flags);
    flags.setColor(Foreground(this, 0x1A));
    canvas->FillRect(gfx::Rect(0, kHeaderHeight, width(), 1),
                     Foreground(this, 0x1A));
    canvas->FillRect(
        gfx::Rect(RailWidth(), kHeaderHeight, 1, height() - kHeaderHeight),
        Foreground(this, 0x14));
  }

 private:
  BrowserWindowInterface* browser() { return browser_view_->browser(); }
  Profile* profile() { return browser()->GetProfile(); }
  PrefService* prefs() { return profile()->GetPrefs(); }

  // Changing a setting rebuilds the page after the click that did it.
  base::RepeatingClosure Then(base::RepeatingClosure change) {
    return base::BindRepeating(
        [](base::WeakPtr<SettingsPage> sheet, base::RepeatingClosure change) {
          change.Run();
          if (sheet) {
            sheet->PostRebuild();
          }
        },
        weak_factory_.GetWeakPtr(), std::move(change));
  }

  void PostRebuild() {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&SettingsPage::Rebuild, weak_factory_.GetWeakPtr()));
  }

  void Rebuild() {
    BuildRail();
    center_->RemoveAllChildViews();
    // After the fields that use them are gone.
    field_controllers_.clear();
    auto* column =
        center_->AddChildView(std::make_unique<views::BoxLayoutView>());
    column->SetOrientation(views::BoxLayout::Orientation::kVertical);
    column->SetBetweenChildSpacing(22);
    column->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kStretch);
    for (const CategoryInfo& info : kCategories) {
      if (Matches(info) && info.category == category_) {
        column->AddChildView(std::make_unique<ThemedLabel>(
            info.label, false, gfx::Font::Weight::SEMIBOLD));
      }
    }
    if (std::ranges::none_of(
            kCategories, [this](const auto& info) { return Matches(info); })) {
      column->AddChildView(std::make_unique<ThemedLabel>(
          u"No matching settings", false, gfx::Font::Weight::NORMAL));
      center_->ContentsChanged();
      scroll_->InvalidateLayout();
      return;
    }
    switch (category_) {
      case Category::kGeneral:
        BuildGeneral(column);
        break;
      case Category::kAppearance:
        BuildAppearance(column);
        break;
      case Category::kTabs:
        BuildTabs(column);
        break;
      case Category::kProfiles:
        BuildProfiles(column);
        break;
      case Category::kSync:
        BuildSync(column);
        break;
      case Category::kSites:
        BuildSites(column);
        break;
      case Category::kPrivacy:
        BuildPrivacy(column);
        break;
      case Category::kPasswords:
        BuildPasswords(column);
        break;
      case Category::kAssistant:
        BuildAssistant(column);
        break;
      case Category::kImport:
        BuildImport(column);
        break;
      case Category::kAbout:
        BuildAbout(column);
        break;
    }
    // The scroll view sizes its contents from their preferred size.
    center_->ContentsChanged();
    scroll_->InvalidateLayout();
    SchedulePaint();
  }

  bool Matches(const CategoryInfo& info) const {
    return filter_.empty() || base::i18n::ToLower(std::u16string(info.label) +
                                                  u" " + info.keywords)
                                  .contains(filter_);
  }

  void Search(const std::u16string& text) {
    filter_ = base::i18n::ToLower(text);
    rail_scroll_->ScrollToOffset(gfx::PointF());
    for (const auto& info : kCategories) {
      if (Matches(info)) {
        Pick(info.category);
        return;
      }
    }
    PostRebuild();
  }

  void BuildRail() {
    rail_->RemoveAllChildViews();
    for (const CategoryInfo& info : kCategories) {
      if (!Matches(info)) {
        continue;
      }
      const bool active = info.category == category_;
      const std::u16string label = info.label;
      const char* icon = info.icon;
      rail_->AddChildView(std::make_unique<PaintedButton>(
          base::BindRepeating(&SettingsPage::Pick, base::Unretained(this),
                              info.category),
          gfx::Size(RailWidth() - 24, 32),
          base::BindRepeating(
              [](bool active, std::u16string label, const char* icon,
                 views::Button* b, gfx::Canvas* canvas, bool hovered) {
                cc::PaintFlags flags;
                flags.setAntiAlias(true);
                if (active || hovered) {
                  flags.setColor(
                      Foreground(b, active ? (IsDark(b) ? 0x1A : 0x12) : 0x0D));
                  canvas->DrawRoundRect(gfx::RectF(b->GetLocalBounds()),
                                        kRadiusControl, flags);
                }
                const gfx::ImageSkia image = gfx::CreateVectorIcon(
                    LucideIcon(icon), 15, active ? Foreground(b) : Muted(b));
                canvas->DrawImageInt(image, 10,
                                     (b->height() - image.height()) / 2);
                if (b->width() < 48) {
                  return;
                }
                canvas->DrawStringRect(
                    label,
                    UiFont(active ? gfx::Font::Weight::MEDIUM
                                  : gfx::Font::Weight::NORMAL),
                    active ? Foreground(b) : Foreground(b, 0xBF),
                    gfx::Rect(35, 0, b->width() - 35, b->height()));
              },
              active, label, icon),
          label));
    }
  }

  void Pick(Category category) {
    category_ = category;
    PostRebuild();
    scroll_->ScrollToOffset(gfx::PointF());
  }

  // ---- Building blocks (Mori's section, card, field, hint, choice,
  // toggle, text_button).

  Card* Section(views::View* column, const std::u16string& title) {
    auto* section =
        column->AddChildView(std::make_unique<views::BoxLayoutView>());
    section->SetOrientation(views::BoxLayout::Orientation::kVertical);
    section->SetBetweenChildSpacing(8);
    section->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kStretch);
    if (!title.empty()) {
      auto* label = section->AddChildView(std::make_unique<ThemedLabel>(
          base::i18n::ToUpper(title), true, gfx::Font::Weight::SEMIBOLD));
      label->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 4)));
    }
    return section->AddChildView(std::make_unique<Card>());
  }

  void Field(views::View* card,
             const std::u16string& label,
             std::unique_ptr<views::View> control) {
    auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
    if (views::IsViewClass<PaintedButton>(control.get())) {
      control->GetViewAccessibility().SetName(label);
    }
    if (width() < 600 && !views::IsViewClass<PaintedButton>(control.get())) {
      row->SetOrientation(views::BoxLayout::Orientation::kVertical);
      row->SetBetweenChildSpacing(6);
      row->SetCrossAxisAlignment(
          views::BoxLayout::CrossAxisAlignment::kStretch);
      row->AddChildView(std::make_unique<ThemedLabel>(label, false));
      row->AddChildView(std::move(control));
      return;
    }
    row->SetBetweenChildSpacing(12);
    row->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    row->SetMinimumCrossAxisSize(30);
    auto* name = row->AddChildView(std::make_unique<ThemedLabel>(label, false));
    name->SetPreferredSize(gfx::Size(kLabelWidth, 20));
    name->SetElideBehavior(gfx::ELIDE_TAIL);
    auto* holder = row->AddChildView(std::make_unique<views::BoxLayoutView>());
    holder->SetMainAxisAlignment(views::BoxLayout::MainAxisAlignment::kStart);
    holder->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    row->SetFlexForView(holder, 1);
    views::View* added = holder->AddChildView(std::move(control));
    if (views::IsViewClass<FlowView>(added)) {
      holder->SetFlexForView(added, 1);
    }
  }

  void Hint(views::View* card, const std::u16string& text) {
    auto* hint = card->AddChildView(std::make_unique<ThemedLabel>(text, true));
    hint->SetMultiLine(true);
  }

  // A segmented control for a few options, wrapping pills for more.
  std::unique_ptr<views::View> Choice(
      std::vector<std::pair<std::u16string, base::RepeatingClosure>> options,
      int selected) {
    const bool segmented = width() >= 600 && options.size() <= kMaxSegments;
    std::unique_ptr<views::View> container;
    if (segmented) {
      auto box = std::make_unique<SegmentBox>();
      container = std::move(box);
    } else {
      container = std::make_unique<FlowView>(6);
    }
    for (size_t i = 0; i < options.size(); ++i) {
      const bool active = static_cast<int>(i) == selected;
      const std::u16string label = options[i].first;
      container->AddChildView(std::make_unique<PaintedButton>(
          Then(options[i].second), gfx::Size(TextWidth(label) + 24, 26),
          base::BindRepeating(
              [](bool active, bool segmented, std::u16string label,
                 views::Button* b, gfx::Canvas* canvas, bool hovered) {
                cc::PaintFlags flags;
                flags.setAntiAlias(true);
                gfx::RectF bounds(b->GetLocalBounds());
                if (active) {
                  flags.setColor(IsDark(b) ? SkColorSetA(SK_ColorWHITE, 0x29)
                                           : SK_ColorWHITE);
                  canvas->DrawRoundRect(bounds, kRadiusControl, flags);
                } else if (hovered) {
                  flags.setColor(Foreground(b, 0x12));
                  canvas->DrawRoundRect(bounds, kRadiusControl, flags);
                }
                if (!segmented && !active) {
                  flags.setStyle(cc::PaintFlags::kStroke_Style);
                  flags.setStrokeWidth(1);
                  flags.setColor(Foreground(b, 0x2A));
                  bounds.Inset(0.5f);
                  canvas->DrawRoundRect(bounds, kRadiusControl - 0.5f, flags);
                }
                canvas->DrawStringRectWithFlags(
                    label,
                    UiFont(active ? gfx::Font::Weight::MEDIUM
                                  : gfx::Font::Weight::NORMAL),
                    active ? Foreground(b) : Foreground(b, 0xBF),
                    b->GetLocalBounds(), gfx::Canvas::TEXT_ALIGN_CENTER);
              },
              active, segmented, label),
          label));
    }
    return container;
  }

  // The grey track a segmented control's options sit in.
  class SegmentBox : public views::BoxLayoutView {
   public:
    SegmentBox() {
      SetInsideBorderInsets(gfx::Insets(2));
      SetBetweenChildSpacing(2);
    }
    void OnPaintBackground(gfx::Canvas* canvas) override {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(Foreground(this, 0x0F));
      canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 8, flags);
    }
  };

  std::unique_ptr<views::View> Toggle(bool on,
                                      base::RepeatingCallback<void(bool)> set) {
    auto toggle = std::make_unique<PaintedButton>(
        Then(base::BindRepeating(set, !on)), gfx::Size(36, 20),
        base::BindRepeating(
            [](bool on, views::Button* b, gfx::Canvas* canvas, bool hovered) {
              cc::PaintFlags flags;
              flags.setAntiAlias(true);
              flags.setColor(on ? Primary(b)
                                : Foreground(b, IsDark(b) ? 0x26 : 0x40));
              canvas->DrawRoundRect(gfx::RectF(b->GetLocalBounds()), 10, flags);
              flags.setColor(SK_ColorWHITE);
              canvas->DrawCircle(gfx::PointF(on ? 26 : 10, 10), 8, flags);
            },
            on),
        on ? u"On" : u"Off");
    toggle->GetViewAccessibility().SetRole(ax::mojom::Role::kSwitch);
    toggle->GetViewAccessibility().SetCheckedState(
        on ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
    return toggle;
  }

  std::unique_ptr<views::View> TextButton(const std::u16string& label,
                                          bool primary,
                                          base::RepeatingClosure run) {
    return std::make_unique<PaintedButton>(
        std::move(run), gfx::Size(TextWidth(label) + 28, 28),
        base::BindRepeating(
            [](bool primary, std::u16string label, views::Button* b,
               gfx::Canvas* canvas, bool hovered) {
              cc::PaintFlags flags;
              flags.setAntiAlias(true);
              flags.setColor(
                  primary ? SkColorSetA(Primary(b), hovered ? 0xE6 : 0xFF)
                          : Foreground(b, hovered ? 0x1F : 0x14));
              canvas->DrawRoundRect(gfx::RectF(b->GetLocalBounds()), 6, flags);
              canvas->DrawStringRectWithFlags(
                  label, UiFont(gfx::Font::Weight::MEDIUM),
                  primary ? SK_ColorWHITE : Foreground(b), b->GetLocalBounds(),
                  gfx::Canvas::TEXT_ALIGN_CENTER);
            },
            primary, label),
        label);
  }

  // Buttons in a row.
  std::unique_ptr<views::View> Buttons(
      std::vector<std::unique_ptr<views::View>> buttons) {
    auto row = std::make_unique<FlowView>(8);
    for (auto& button : buttons) {
      row->AddChildView(std::move(button));
    }
    return row;
  }

  // A row of a list (a route, a boost): text and a Remove button.
  void ListRow(views::View* card,
               const std::u16string& text,
               base::RepeatingClosure remove) {
    auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
    row->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* label = row->AddChildView(std::make_unique<ThemedLabel>(text, false));
    label->SetElideBehavior(gfx::ELIDE_MIDDLE);
    row->SetFlexForView(label, 1);
    row->AddChildView(TextButton(u"Remove", false, Then(std::move(remove))));
  }

  void OpenPage(const GURL& url) {
    BrowserWindowInterface* b = browser();
    chrome::AddTabAt(b, url, IndexForNewTab(b), /*foreground=*/true);
  }

  void RunCommand(int command_id) {
    BrowserWindowInterface* b = browser();
    chrome::ExecuteCommand(b, command_id);
  }

  base::RepeatingClosure Open(const char* url) {
    return base::BindRepeating(&SettingsPage::OpenPage, base::Unretained(this),
                               GURL(url));
  }

  base::RepeatingClosure Command(int command_id) {
    return base::BindRepeating(&SettingsPage::RunCommand,
                               base::Unretained(this), command_id);
  }

  base::RepeatingCallback<void(bool)> BoolPref(const char* name) {
    return base::BindRepeating([](PrefService* prefs, const char* name,
                                  bool on) { prefs->SetBoolean(name, on); },
                               prefs(), name);
  }

  // ---- Categories.

  // Offer ordinary Google search without opting the user into it or changing
  // the ungoogled default. This entry is persisted in Chromium's engine model.
  static void EnsureGoogleEngine(TemplateURLService* engines) {
    if (!engines->GetTemplateURLForKeyword(u"google.com")) {
      TemplateURLData data;
      data.SetShortName(u"Google");
      data.SetKeyword(u"google.com");
      data.SetURL("https://www.google.com/search?q={searchTerms}");
      data.safe_for_autoreplace = false;
      data.is_active = TemplateURLData::ActiveStatus::kTrue;
      engines->Add(std::make_unique<TemplateURL>(data));
    }
  }

  void SearchEnginesLoaded() {
    auto* engines = TemplateURLServiceFactory::GetForProfile(profile());
    if (engines && engines->loaded()) {
      EnsureGoogleEngine(engines);
      PostRebuild();
    }
  }

  void BuildGeneral(views::View* column) {
    if (profile()->IsNewProfile() && !profile()->IsOffTheRecord() &&
        !setup_dismissed_ && filter_.empty()) {
      Card* welcome = Section(column, u"Welcome to Mori");
      Hint(welcome,
           u"Bring your tabs over, choose a theme, and set up the sidebar. "
           u"Use the command bar to search, type > for actions, or @tabs to "
           u"switch tabs." +
               ShortcutHint(IDC_FOCUS_LOCATION));
      auto actions = std::make_unique<FlowView>(8);
      auto link = [&](const std::u16string& label, Category category) {
        actions->AddChildView(
            TextButton(label, false,
                       base::BindRepeating(&SettingsPage::Pick,
                                           base::Unretained(this), category)));
      };
      link(u"Import", Category::kImport);
      link(u"Theme", Category::kAppearance);
      link(u"Sidebar", Category::kTabs);
      actions->AddChildView(TextButton(u"Skip", false,
                                       base::BindRepeating(
                                           [](SettingsPage* page) {
                                             page->setup_dismissed_ = true;
                                             page->PostRebuild();
                                           },
                                           base::Unretained(this))));
      welcome->AddChildView(std::move(actions));
    }
    Card* startup = Section(column, u"Startup");
    const bool restore = SessionStartupPref::GetStartupPref(profile()).type ==
                         SessionStartupPref::LAST;
    auto set_startup = [](Profile* p, SessionStartupPref::Type type) {
      SessionStartupPref::SetStartupPref(p, SessionStartupPref(type));
    };
    Field(startup, u"On startup",
          Choice(
              {{u"Restore tabs", base::BindRepeating(set_startup, profile(),
                                                     SessionStartupPref::LAST)},
               {u"New tab", base::BindRepeating(set_startup, profile(),
                                                SessionStartupPref::DEFAULT)}},
              restore ? 0 : 1));

    Card* search = Section(column, u"Search");
    TemplateURLService* engines =
        TemplateURLServiceFactory::GetForProfile(profile());
    std::u16string engine_name;
    if (engines) {
      engines->Load();
      const TemplateURL* current = engines->GetDefaultSearchProvider();
      engine_name = current ? current->short_name() : u"";
      std::vector<std::pair<std::u16string, base::RepeatingClosure>> options;
      int selected = -1;
      for (TemplateURL* engine : engines->GetTemplateURLs()) {
        if (engine != current && !engines->CanMakeDefault(engine)) {
          continue;
        }
        if (engine == current) {
          selected = options.size();
        }
        options.emplace_back(
            engine->short_name(),
            base::BindRepeating(
                [](TemplateURLService* service, std::u16string keyword) {
                  if (TemplateURL* engine =
                          service->GetTemplateURLForKeyword(keyword);
                      engine && service->CanMakeDefault(engine)) {
                    service->SetUserSelectedDefaultSearchProvider(engine);
                  }
                },
                engines, engine->keyword()));
      }
      if (!options.empty()) {
        Field(search, u"Search engine", Choice(std::move(options), selected));
      }
    }
    Field(search, u"Search suggestions",
          Toggle(prefs()->GetBoolean(prefs::kSearchSuggestEnabled),
                 BoolPref(prefs::kSearchSuggestEnabled)));
    Hint(search,
         u"What you type in the command bar is sent to " +
             (engine_name.empty() ? u"your search engine" : engine_name) +
             u" for suggestions.");

    Card* browser_card = Section(column, u"Default browser");
    auto* status =
        browser_card->AddChildView(std::make_unique<views::BoxLayoutView>());
    status->SetCrossAxisAlignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    status->SetBetweenChildSpacing(12);
    auto* status_label = status->AddChildView(std::make_unique<ThemedLabel>(
        default_browser_ == shell_integration::IS_DEFAULT
            ? u"Mori is your default browser."
        : default_browser_ == shell_integration::NOT_DEFAULT ||
                default_browser_ == shell_integration::OTHER_MODE_IS_DEFAULT
            ? u"Another browser opens links from other apps."
            : u"Your desktop doesn't say which browser is the default.",
        false));
    status->SetFlexForView(status_label, 1);
    if (default_browser_ != shell_integration::IS_DEFAULT && CanMakeDefault()) {
      auto* button = status->AddChildView(TextButton(
          setting_default_browser_ ? u"Setting…" : u"Make Default", true,
          base::BindRepeating(&SettingsPage::MakeDefault,
                              weak_factory_.GetWeakPtr())));
      button->SetEnabled(!setting_default_browser_);
    }
    if (!CanMakeDefault()) {
      Hint(browser_card,
           u"Changing the default browser is disabled on this system.");
    } else if (default_browser_requested_ &&
               default_browser_ != shell_integration::IS_DEFAULT) {
      Hint(
          browser_card,
          u"Confirm the change in your system's dialog if prompted. "
          u"If Mori is not selected, try again or choose Mori in your system's "
          u"default browser settings.");
    }

    Card* links = Section(column, u"Links from other apps");
    const bool little = LinksOpenInLittle(profile());
    auto set_little = [](Profile* p, bool little) {
      SetLinksOpenInLittle(p, little);
    };
    Field(
        links, u"Open links in",
        Choice(
            {{u"Little Mori", base::BindRepeating(set_little, profile(), true)},
             {u"A new tab", base::BindRepeating(set_little, profile(), false)}},
            little ? 0 : 1));
    Hint(links, little ? u"A link from another app opens in a small window; "
                         u"“Open in Mori” keeps it as a tab."
                       : u"A link from another app opens as a tab in the "
                         u"window you used last.");
  }

  bool CanMakeDefault() {
    const auto* policy = g_browser_process->local_state()->FindPreference(
        prefs::kDefaultBrowserSettingEnabled);
    return shell_integration::CanSetAsDefaultBrowser() &&
           !(policy && policy->IsManaged() && !policy->GetValue()->GetBool());
  }

  void RefreshDefaultBrowser() {
    if (category_ == Category::kGeneral) {
      CheckDefaultBrowser();
    }
  }

  void CheckDefaultBrowser() {
    if (checking_default_browser_ || setting_default_browser_) {
      return;
    }
    checking_default_browser_ = true;
    base::MakeRefCounted<shell_integration::DefaultBrowserWorker>()
        ->StartCheckIsDefault(base::BindOnce(&SettingsPage::OnDefaultBrowser,
                                             weak_factory_.GetWeakPtr()));
  }

  void OnDefaultBrowser(shell_integration::DefaultWebClientState state) {
    checking_default_browser_ = false;
    if (default_browser_ == state) {
      return;
    }
    default_browser_ = state;
    if (category_ == Category::kGeneral) {
      PostRebuild();
    }
  }

  void MakeDefault() {
    if (setting_default_browser_ || !CanMakeDefault()) {
      return;
    }
    setting_default_browser_ = true;
    default_browser_requested_ = true;
    PostRebuild();
    base::MakeRefCounted<shell_integration::DefaultBrowserWorker>()
        ->StartSetAsDefault(base::BindOnce(&SettingsPage::OnSetDefaultBrowser,
                                           weak_factory_.GetWeakPtr()));
  }

  void OnSetDefaultBrowser(shell_integration::DefaultWebClientState state) {
    setting_default_browser_ = false;
    default_browser_ = state;
    // A failed/cancelled attempt must re-enable the button too. On macOS
    // this callback can precede the user's answer; the timer rechecks it.
    if (category_ == Category::kGeneral) {
      PostRebuild();
    }
  }

  void ApplyThemeCode() {
    auto colors = ParseThemeCode(theme_code_);
    invalid_theme_ = !colors;
    if (colors) {
      SetTheme(browser(), colors);
    }
    PostRebuild();
  }

  void BuildAppearance(views::View* column) {
    Card* window = Section(column, u"Window");
    ThemeService* themes = ThemeServiceFactory::GetForProfile(profile());
    const ThemeService::BrowserColorScheme scheme =
        themes->GetBrowserColorScheme();
    auto set_scheme = [](ThemeService* t, ThemeService::BrowserColorScheme s) {
      t->SetBrowserColorScheme(s);
    };
    Field(window, u"Appearance",
          Choice({{u"System", base::BindRepeating(
                                  set_scheme, themes,
                                  ThemeService::BrowserColorScheme::kSystem)},
                  {u"Light", base::BindRepeating(
                                 set_scheme, themes,
                                 ThemeService::BrowserColorScheme::kLight)},
                  {u"Dark", base::BindRepeating(
                                set_scheme, themes,
                                ThemeService::BrowserColorScheme::kDark)}},
                 static_cast<int>(scheme)));

    auto style = [this](PageStyle value) {
      return base::BindRepeating(&SetPageStyle, browser_view_.get(), value);
    };
    Field(window, u"Page edges",
          Choice({{u"Adaptive", style(PageStyle::kAdaptive)},
                  {u"Minimal", style(PageStyle::kMinimal)},
                  {u"Rounded", style(PageStyle::kRounded)}},
                 static_cast<int>(GetPageStyle(browser_view_))));
    Hint(window,
         u"Applies to this window. Adaptive reduces the inset in narrow "
         u"windows. Minimal removes it.");
    Card* theme = Section(column, u"Theme");
    const ThemeColors current = GetTheme(browser());
    auto swatches = std::make_unique<FlowView>(6);
    auto add_swatch = [&](ThemeColors colors, const std::u16string& name) {
      const bool selected = current == colors;
      swatches->AddChildView(std::make_unique<PaintedButton>(
          Then(base::BindRepeating(
              [](SettingsPage* sheet, ThemeColors colors) {
                sheet->invalid_theme_ = false;
                SetTheme(sheet->browser(), colors);
              },
              base::Unretained(this), colors)),
          gfx::Size(30, 30),
          base::BindRepeating(
              [](std::optional<std::pair<SkColor, SkColor>> colors,
                 bool selected, views::Button* b, gfx::Canvas* canvas,
                 bool hovered) {
                cc::PaintFlags flags;
                flags.setAntiAlias(true);
                const gfx::PointF center =
                    gfx::RectF(b->GetLocalBounds()).CenterPoint();
                if (selected || hovered) {
                  flags.setColor(Foreground(b, selected ? 0x2A : 0x14));
                  canvas->DrawRoundRect(gfx::RectF(b->GetLocalBounds()), 8,
                                        flags);
                }
                if (!colors) {
                  flags.setStyle(cc::PaintFlags::kStroke_Style);
                  flags.setStrokeWidth(1.5f);
                  flags.setColor(Muted(b));
                  canvas->DrawCircle(center, 9, flags);
                  canvas->DrawLine(gfx::PointF(center.x() - 6, center.y() + 6),
                                   gfx::PointF(center.x() + 6, center.y() - 6),
                                   flags);
                  return;
                }
                const SkPoint points[2] = {
                    SkPoint::Make(center.x() - 9, center.y() - 9),
                    SkPoint::Make(center.x() + 9, center.y() + 9)};
                const SkColor4f stops[2] = {
                    SkColor4f::FromColor(colors->first),
                    SkColor4f::FromColor(colors->second)};
                flags.setColor(SK_ColorBLACK);
                flags.setShader(cc::PaintShader::MakeLinearGradient(
                    points, stops, nullptr, 2, SkTileMode::kClamp));
                canvas->DrawCircle(center, 10, flags);
              },
              colors, selected),
          name));
    };
    add_swatch(std::nullopt,
               HasNamedSpace(browser()) ? u"Use profile theme" : u"No theme");
    for (const auto& preset : kThemePresets) {
      add_swatch(std::pair{preset.base, preset.accent}, preset.name);
    }
    for (const auto& colors : kThemeGradients) {
      add_swatch(colors, u"Gradient");
    }
    Field(theme, u"Wash", std::move(swatches));
    const auto* selected =
        std::ranges::find_if(kThemePresets, [&](const auto& preset) {
          return current == std::pair{preset.base, preset.accent};
        });
    Hint(theme, selected == std::end(kThemePresets)
                    ? u"Choose a gradient for the sidebar and window edges."
                    : std::u16string(u"Current theme: ") + selected->name);
    if (HasNamedSpace(browser())) {
      Hint(theme,
           u"This theme applies to windows with this Space name. Choose the "
           u"first swatch to inherit the profile theme.");
    }
    if (!invalid_theme_) {
      theme_code_ = ThemeCode(current);
    }
    Field(theme, u"Theme code",
          TextField(&theme_code_, u"#17221D #94C5A5", u"Theme code"));
    Hint(theme, invalid_theme_ ? u"Enter one or two colors in #RRGGBB format."
                               : u"Copy this code to share. Paste one color "
                                 u"for a solid tint or two for a gradient.");
    auto apply = std::make_unique<FlowView>(8);
    apply->AddChildView(
        TextButton(u"Apply colors", true,
                   base::BindRepeating(&SettingsPage::ApplyThemeCode,
                                       base::Unretained(this))));
    theme->AddChildView(std::move(apply));
  }

  std::u16string ShortcutHint(int command) {
    ui::Accelerator key;
    return browser_view_->GetAccelerator(command, &key)
               ? u" Shortcut: " + key.GetShortcutText()
               : std::u16string();
  }

  void BuildTabs(views::View* column) {
    sidebar_mode_ = GetSidebarMode(browser());
    Card* sidebar = Section(column, u"Sidebar");
    auto mode = [this](SidebarMode value) {
      return base::BindRepeating(&SetSidebarMode, browser(), value);
    };
    Field(sidebar, u"Layout",
          Choice({{u"Expanded", mode(SidebarMode::kExpanded)},
                  {u"Compact", mode(SidebarMode::kCompact)},
                  {u"Hidden", mode(SidebarMode::kHidden)}},
                 static_cast<int>(sidebar_mode_)));
    Hint(sidebar, u"Move to the left edge to reveal a hidden sidebar." +
                      ShortcutHint(IDC_TOGGLE_VERTICAL_TABS));
    if (auto* state = tabs::VerticalTabStripStateController::From(browser())) {
      Field(
          sidebar, u"Expand on hover",
          Toggle(state->IsExpandOnHoverEnabled(),
                 base::BindRepeating(
                     [](BrowserWindowInterface* b, bool value) {
                       if (auto* state =
                               tabs::VerticalTabStripStateController::From(b)) {
                         state->SetExpandOnHoverEnabled(value);
                       }
                     },
                     browser())));
    }
    Field(sidebar, u"Tab previews",
          Toggle(g_browser_process->local_state()->GetBoolean(
                     prefs::kHoverCardImagesEnabled),
                 base::BindRepeating([](bool enabled) {
                   g_browser_process->local_state()->SetBoolean(
                       prefs::kHoverCardImagesEnabled, enabled);
                 })));
    Hint(sidebar, u"Hover over a tab to see its details. Double-click the sidebar edge to reset its width.");
    Card* pip = Section(column, u"Picture in Picture");
    Field(pip, u"Enable PiP",
          Toggle(prefs()->GetBoolean(kPictureInPictureEnabled),
                 BoolPref(kPictureInPictureEnabled)));
    Field(pip, u"Video hover button",
          Toggle(prefs()->GetBoolean(kPictureInPictureHover),
                 BoolPref(kPictureInPictureHover)));
    Field(pip, u"On tab switch",
          Toggle(prefs()->GetBoolean(kPictureInPictureAuto),
                 BoolPref(kPictureInPictureAuto)));
    Hint(pip,
         u"Open a floating player when you leave a tab with a playing video.");
    Field(pip, u"Return to tab",
          Toggle(prefs()->GetBoolean(kPictureInPictureReturn),
                 BoolPref(kPictureInPictureReturn)));
    Hint(pip,
         u"Close an automatically opened player when you return to its tab. "
         u"Use the video hover button to open PiP manually." +
             ShortcutHint(kCommandPictureInPicture));
    Card* idle = Section(column, u"Idle tabs");
    namespace tuning = performance_manager::user_tuning::prefs;
    // Memory Saver is a setting of the whole browser (local state).
    PrefService* local_state = g_browser_process->local_state();
    const bool sleep = local_state->GetInteger(tuning::kMemorySaverModeState) ==
                       static_cast<int>(tuning::MemorySaverModeState::kEnabled);
    Field(idle, u"Sleep idle tabs",
          Toggle(sleep,
                 base::BindRepeating(
                     [](PrefService* prefs, bool on) {
                       prefs->SetInteger(
                           tuning::kMemorySaverModeState,
                           static_cast<int>(
                               on ? tuning::MemorySaverModeState::kEnabled
                                  : tuning::MemorySaverModeState::kDisabled));
                     },
                     local_state)));
    Hint(idle, u"Sleeping tabs stay in the sidebar but free their memory.");
    const int hours = ArchiveAfterHours(profile());
    std::vector<std::pair<std::u16string, base::RepeatingClosure>> options;
    int selected = -1;
    for (const auto& [value, label] : kArchiveOptions) {
      if (value == hours) {
        selected = options.size();
      }
      options.emplace_back(
          label, base::BindRepeating(&SetArchiveAfterHours, profile(), value));
    }
    Field(idle, u"Archive idle tabs", Choice(std::move(options), selected));
    Hint(idle,
         u"Tabs you haven't looked at close, and stay in the "
         u"library's Archive. Favorites and playing tabs stay.");
  }

  void BuildProfiles(views::View* column) {
    Card* spaces = Section(column, u"Spaces");
    Hint(spaces,
         u"Each Space is a window with its own tabs, folders and favorites. "
         u"Spaces in the same profile share sign-ins. Use a separate profile "
         u"for another account." +
             ShortcutHint(kCommandSpaces));
    auto actions = std::make_unique<FlowView>(8);
    actions->AddChildView(TextButton(u"Switch or create a Space", false,
                                     Command(kCommandSpaces)));
    actions->AddChildView(
        TextButton(u"Name this Space", false, Command(IDC_NAME_WINDOW)));
    spaces->AddChildView(std::move(actions));
    Card* profiles = Section(column, u"Profiles");
    Hint(profiles,
         u"Each profile has its own tabs, history, passwords and "
         u"extensions, in a window of its own.");
    profiles->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(
          u"Manage Profiles…", false,
          base::BindRepeating(
              [](base::WeakPtr<SettingsPage> sheet) {
                if (!sheet) {
                  return;
                }
                ProfilePicker::Show(ProfilePicker::Params::FromEntryPoint(
                    ProfilePicker::EntryPoint::kProfileMenuManageProfiles));
              },
              weak_factory_.GetWeakPtr())));
      return buttons;
    }()));
  }

  void BuildSites(views::View* column) {
    Card* boosts = Section(column, u"Boosts");
    const std::vector<std::string> sites = ListBoostedSites(profile());
    for (const std::string& host : sites) {
      ListRow(boosts, base::UTF8ToUTF16(host),
              base::BindRepeating(&RemoveBoost, profile(), host));
    }
    if (sites.empty()) {
      Hint(boosts, u"Boost a site from its tab's menu." +
                       ShortcutHint(kCommandBoostSite));
    }

    Card* permissions = Section(column, u"Permissions");
    Hint(permissions,
         u"Camera, microphone, location, notifications and the "
         u"rest, for each site.");
    permissions->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(u"Site Permissions…", false,
                                   Open("chrome://settings/content")));
      return buttons;
    }()));
  }

  void BuildPrivacy(views::View* column) {
    Card* tracking = Section(column, u"Tracking");
    Field(tracking, u"Send Do Not Track",
          Toggle(prefs()->GetBoolean(prefs::kEnableDoNotTrack),
                 BoolPref(prefs::kEnableDoNotTrack)));
    Hint(tracking,
         u"Asks sites not to track you. Pages loaded before keep the "
         u"old setting until reloaded.");
    const bool block =
        prefs()->GetInteger(prefs::kCookieControlsMode) ==
        static_cast<int>(
            content_settings::CookieControlsMode::kBlockThirdParty);
    auto set_cookies = [](PrefService* p, bool block) {
      p->SetInteger(
          prefs::kCookieControlsMode,
          static_cast<int>(
              block ? content_settings::CookieControlsMode::kBlockThirdParty
                    : content_settings::CookieControlsMode::kIncognitoOnly));
    };
    Field(tracking, u"Third-party cookies",
          Choice({{u"Allow", base::BindRepeating(set_cookies, prefs(), false)},
                  {u"Block", base::BindRepeating(set_cookies, prefs(), true)}},
                 block ? 1 : 0));
    Hint(tracking,
         u"Sites embedded in a page can't use their cookies. Some "
         u"sign-in buttons and comment widgets may stop working.");
    Field(tracking, u"Secure connections",
          Toggle(prefs()->GetBoolean(prefs::kHttpsOnlyModeEnabled),
                 BoolPref(prefs::kHttpsOnlyModeEnabled)));
    Hint(tracking,
         u"Pages load over HTTPS, and Mori asks before opening a "
         u"site that doesn't support it.");

    Card* clear = Section(column, u"Clear browsing data");
    Hint(clear, u"History, cookies, cached files and more, for a time range.");
    clear->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(u"Clear Browsing Data…", false,
                                   Command(IDC_CLEAR_BROWSING_DATA)));
      buttons.push_back(TextButton(u"More Privacy Settings…", false,
                                   Open("chrome://settings/privacy")));
      return buttons;
    }()));
  }

  void BuildPasswords(views::View* column) {
    Card* passwords = Section(column, u"Passwords");
    Field(passwords, u"Offer to save",
          Toggle(prefs()->GetBoolean(
                     password_manager::prefs::kCredentialsEnableService),
                 BoolPref(password_manager::prefs::kCredentialsEnableService)));
    Hint(passwords,
         u"Mori offers to save the passwords you type, and fills "
         u"them in next time.");
    passwords->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(
          TextButton(u"Open Password Manager", false,
                     Open("chrome://password-manager/passwords")));
      return buttons;
    }()));
  }

  void BuildAssistant(views::View* column) {
    Card* assistant = Section(column, u"Assistant");
    Hint(assistant,
         codex_.has_value()
             ? (codex_->empty()
                    ? u"The assistant runs on Codex, which isn't installed. "
                      u"Install it and sign in with `codex login`."
                    : u"The assistant runs on Codex (" +
                          codex_->LossyDisplayName() +
                          u"), with your Codex sign-in. It asks before it "
                          u"reads a page or changes anything.")
             : u"Looking for Codex…");
    assistant->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(
          IsAssistantOpen(browser()) ? u"Hide Assistant" : u"Show Assistant",
          false,
          base::BindRepeating(
              [](base::WeakPtr<SettingsPage> sheet, BrowserWindowInterface* b) {
                if (!sheet) {
                  return;
                }
                ToggleAssistant(b);
              },
              weak_factory_.GetWeakPtr(), browser())));
      return buttons;
    }()));
    if (!codex_.has_value() && !codex_pending_) {
      codex_pending_ = true;
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock()}, base::BindOnce(&FindCodexBinary),
          base::BindOnce(&SettingsPage::OnCodex, weak_factory_.GetWeakPtr()));
    }
  }

  void OnCodex(std::optional<base::FilePath> path) {
    codex_ = path.value_or(base::FilePath());
    codex_pending_ = false;
    if (category_ == Category::kAssistant) {
      PostRebuild();
    }
  }

  // ---- Sync.

  // Passes a text field's edits on (the sheet is rebuilt often; what was
  // typed lives in the page).
  class FieldController : public views::TextfieldController {
   public:
    explicit FieldController(
        base::RepeatingCallback<void(const std::u16string&)> changed)
        : changed_(std::move(changed)) {}
    void ContentsChanged(views::Textfield* sender,
                         const std::u16string& new_contents) override {
      changed_.Run(new_contents);
    }

   private:
    base::RepeatingCallback<void(const std::u16string&)> changed_;
  };

  std::unique_ptr<views::Textfield> TextField(std::u16string* text,
                                              const std::u16string& placeholder,
                                              const std::u16string& name) {
    auto field = std::make_unique<views::Textfield>();
    field->SetText(*text);
    field->SetPlaceholderText(placeholder);
    field->SetFontList(UiFont());
    field->SetTextColorId(kColorOmniboxText);
    field->SetPlaceholderTextColorId(kColorOmniboxResultsTextDimmed);
    field->SetBorder(views::CreatePaddedBorder(
        views::CreateRoundedRectBorder(1, kRadiusControl,
                                       Foreground(this, 0x2A)),
        gfx::Insets::VH(3, 7)));
    field->SetBackground(views::CreateRoundedRectBackground(
        IsDark(this) ? SkColorSetA(SK_ColorWHITE, 0x0D) : SK_ColorWHITE,
        kRadiusControl));
    field->SetPreferredSize(gfx::Size(300, 28));
    field->GetViewAccessibility().SetName(name);
    field_controllers_.push_back(
        std::make_unique<FieldController>(base::BindRepeating(
            [](std::u16string* text, const std::u16string& contents) {
              *text = contents;
            },
            base::Unretained(text))));
    field->SetController(field_controllers_.back().get());
    return field;
  }

  void OnSyncStatus() {
    if (category_ == Category::kSync && !sync_busy_) {
      PostRebuild();
    }
  }

  void OnSyncSetUp(std::optional<std::u16string> error) {
    sync_busy_ = false;
    sync_error_ = error.value_or(std::u16string());
    if (!error) {
      sync_secret_.clear();
      // The key of a new server is what the next device needs.
      sync_key_shown_ = !sync_joining_;
    }
    PostRebuild();
  }

  void StartSyncSetup() {
    if (sync_busy_) {
      return;
    }
    sync_busy_ = true;
    sync_error_.clear();
    auto done =
        base::BindOnce(&SettingsPage::OnSyncSetUp, weak_factory_.GetWeakPtr());
    const std::string server = base::UTF16ToUTF8(sync_server_);
    const std::string secret = base::UTF16ToUTF8(sync_secret_);
    PostRebuild();
    if (sync_joining_) {
      JoinSync(profile(), server, secret, std::move(done));
    } else {
      SetUpSync(profile(), server, secret, std::move(done));
    }
  }

  static std::u16string SyncStateText(const SyncStatus& status) {
    switch (status.state) {
      case SyncStatus::State::kOff:
        return u"Off";
      case SyncStatus::State::kStarting:
        return u"Starting…";
      case SyncStatus::State::kSyncing:
        return u"Syncing…";
      case SyncStatus::State::kError:
        return status.error;
      case SyncStatus::State::kSynced: {
        // Refreshed at least every minute, as the server answers.
        const base::TimeDelta age = base::Time::Now() - status.last_synced;
        return status.last_synced.is_null() || age < base::Minutes(1)
                   ? u"Up to date"
                   : u"Up to date, synced " +
                         ui::TimeFormat::Simple(ui::TimeFormat::FORMAT_ELAPSED,
                                                ui::TimeFormat::LENGTH_SHORT,
                                                age);
      }
    }
    return std::u16string();
  }

  void BuildSync(views::View* column) {
    const SyncStatus status = GetSyncStatus(profile());
    if (status.state == SyncStatus::State::kOff) {
      Card* sync = Section(column, u"");
      Hint(sync,
           u"Keep bookmarks, boosts, the theme and these settings the "
           u"same on your devices, through your own mori-sync server on "
           u"Tailscale. They are encrypted here first: the server can't "
           u"read them.");
      Field(sync, u"Server",
            TextField(&sync_server_, u"myserver:8787", u"Sync server"));
      Field(sync, u"This server is",
            Choice({{u"New", base::BindRepeating(
                                 [](bool* joining) { *joining = false; },
                                 base::Unretained(&sync_joining_))},
                    {u"Already set up",
                     base::BindRepeating([](bool* joining) { *joining = true; },
                                         base::Unretained(&sync_joining_))}},
                   sync_joining_ ? 1 : 0));
      if (sync_joining_) {
        Field(sync, u"Sync key",
              TextField(&sync_secret_, u"From Settings > Sync on that device",
                        u"Sync key"));
      } else {
        Field(sync, u"Setup code",
              TextField(&sync_secret_, u"XXXX-XXXX-XXXX-XXXX", u"Setup code"));
        Hint(sync,
             u"mori-sync prints its setup code when it starts, and keeps "
             u"it in the file setup-code in its data folder.");
      }
      // StartSyncSetup ignores presses while it's connecting.
      sync->AddChildView(Buttons([&] {
        std::vector<std::unique_ptr<views::View>> buttons;
        buttons.push_back(
            TextButton(sync_busy_ ? u"Connecting…"
                                  : (sync_joining_ ? u"Join" : u"Set Up Sync"),
                       true,
                       base::BindRepeating(&SettingsPage::StartSyncSetup,
                                           weak_factory_.GetWeakPtr())));
        return buttons;
      }()));
      if (!sync_error_.empty()) {
        Hint(sync, sync_error_);
      }
      return;
    }

    Card* sync = Section(column, u"");
    Field(
        sync, u"Server",
        std::make_unique<ThemedLabel>(base::UTF8ToUTF16(status.server), false));
    auto state = std::make_unique<ThemedLabel>(
        SyncStateText(status), status.state == SyncStatus::State::kSynced);
    state->SetMultiLine(true);
    Field(sync, u"Status", std::move(state));
    Hint(sync,
         u"Bookmarks, boosts, the theme, links from other apps and "
         u"tab archiving sync. Changes arrive within seconds while "
         u"both devices are on Tailscale.");
    sync->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(
          u"Sync Now", false, Then(base::BindRepeating(&SyncNow, profile()))));
      buttons.push_back(
          TextButton(u"Turn Off Sync", false,
                     Then(base::BindRepeating(
                         [](Profile* p, bool* shown) {
                           *shown = false;
                           TurnOffSync(p);
                         },
                         profile(), base::Unretained(&sync_key_shown_)))));
      return buttons;
    }()));
    Hint(sync, u"Turning sync off keeps your data, here and on the server.");

    Card* device = Section(column, u"Add a device");
    Hint(device,
         u"On the other device, open Settings > Sync, choose "
         u"“Already set up”, and enter this server and the sync key.");
    if (sync_key_shown_) {
      auto* key = device->AddChildView(std::make_unique<ThemedLabel>(
          base::UTF8ToUTF16(GetSyncKey(profile())), false,
          gfx::Font::Weight::MEDIUM));
      key->SetSelectable(true);
      key->SetMultiLine(true);
    }
    device->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(TextButton(
          sync_key_shown_ ? u"Hide Sync Key" : u"Show Sync Key", false,
          Then(base::BindRepeating([](bool* shown) { *shown = !*shown; },
                                   base::Unretained(&sync_key_shown_)))));
      buttons.push_back(TextButton(
          u"Copy Sync Key", false,
          base::BindRepeating(
              [](Profile* p) {
                ui::ScopedClipboardWriter(ui::ClipboardBuffer::kCopyPaste)
                    .WriteText(base::UTF8ToUTF16(GetSyncKey(p)));
              },
              profile())));
      return buttons;
    }()));
    Hint(device,
         u"The key unlocks everything you sync. Keep it like a "
         u"password; with it, a device on your tailnet can join.");
  }

  void BuildImport(views::View* column) {
    Card* import = Section(column, u"Import from another browser");
    auto import_from = [](base::WeakPtr<SettingsPage> sheet,
                          BrowserWindowInterface* b, ImportSource source) {
      if (sheet) {
        ImportTabs(b, source);
      }
    };
    import->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      for (const auto& [label, source] :
           {std::pair{u"Zen", ImportSource::kZen},
            std::pair{u"Firefox", ImportSource::kFirefox},
            std::pair{u"Arc", ImportSource::kArc}}) {
        buttons.push_back(TextButton(
            label, false,
            base::BindRepeating(import_from, weak_factory_.GetWeakPtr(),
                                browser(), source)));
      }
      buttons.push_back(TextButton(u"Chrome and Others…", false,
                                   Command(IDC_IMPORT_SETTINGS)));
      return buttons;
    }()));
    Hint(import,
         u"Open tabs, and the tabs of Zen workspaces and Arc spaces, "
         u"join your tabs; Zen essentials and Arc favorites become "
         u"favorites. The other browser's files are only read.");
  }

  void BuildAbout(views::View* column) {
    Card* about = Section(column, u"");
    auto* row = about->AddChildView(std::make_unique<views::BoxLayoutView>());
    row->SetBetweenChildSpacing(12);
    row->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    row->AddChildView(std::make_unique<PaintedButton>(
        views::Button::PressedCallback(), gfx::Size(28, 28),
        base::BindRepeating([](views::Button* b, gfx::Canvas* canvas,
                               bool hovered) {
          canvas->DrawImageInt(
              gfx::CreateVectorIcon(LucideIcon("trees"), 28, Primary(b)), 0, 0);
        }),
        u"Mori"));
    auto* text = row->AddChildView(std::make_unique<views::BoxLayoutView>());
    text->SetOrientation(views::BoxLayout::Orientation::kVertical);
    text->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kStart);
    text->AddChildView(std::make_unique<ThemedLabel>(
        u"Mori", false, gfx::Font::Weight::SEMIBOLD));
    text->AddChildView(std::make_unique<ThemedLabel>(
        u"Built on Chromium " +
            base::UTF8ToUTF16(std::string(version_info::GetVersionNumber())),
        true));

    Card* more = Section(column, u"More settings");
    Hint(more,
         u"Everything Mori doesn't show here: languages, downloads, "
         u"accessibility, system and more.");
    more->AddChildView(Buttons([&] {
      std::vector<std::unique_ptr<views::View>> buttons;
      buttons.push_back(
          TextButton(u"All Settings…", false, Open("chrome://settings")));
      buttons.push_back(
          TextButton(u"Extensions…", false, Command(IDC_MANAGE_EXTENSIONS)));
      buttons.push_back(TextButton(u"Keyboard Shortcuts", false,
                                   Command(kCommandShowShortcuts)));
      return buttons;
    }()));
  }

  raw_ptr<BrowserView> browser_view_;
  raw_ptr<views::Textfield> search_ = nullptr;
  std::unique_ptr<FieldController> search_controller_;
  std::u16string filter_;
  std::u16string theme_code_;
  bool invalid_theme_ = false;
  bool setup_dismissed_ = false;
  SidebarMode sidebar_mode_ = SidebarMode::kExpanded;
  Category category_ = Category::kGeneral;
  raw_ptr<views::BoxLayoutView> header_ = nullptr;
  raw_ptr<views::ScrollView> rail_scroll_ = nullptr;
  raw_ptr<views::BoxLayoutView> rail_ = nullptr;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<CenterColumn> center_ = nullptr;
  shell_integration::DefaultWebClientState default_browser_ =
      shell_integration::UNKNOWN_DEFAULT;
  bool checking_default_browser_ = false;
  bool setting_default_browser_ = false;
  bool default_browser_requested_ = false;
  base::RepeatingTimer default_browser_timer_;
  std::optional<base::FilePath> codex_;
  bool codex_pending_ = false;
  base::CallbackListSubscription engines_loaded_;
  // Sync's page: what was typed, and the setup in progress.
  std::u16string sync_server_;
  std::u16string sync_secret_;
  bool sync_joining_ = false;
  bool sync_busy_ = false;
  bool sync_key_shown_ = false;
  std::u16string sync_error_;
  std::vector<std::unique_ptr<FieldController>> field_controllers_;
  base::CallbackListSubscription sync_status_;
  base::CallbackListSubscription collapse_;
  base::WeakPtrFactory<SettingsPage> weak_factory_{this};
};

BEGIN_METADATA(SettingsPage)
END_METADATA

constexpr char kSettingsUrl[] = "chrome://mori-settings/";

// Use the same compositor layer as the native new tab page. Only display
// controls for a committed internal navigation, never over a pending URL.
class Settings : public views::ViewObserver {
 public:
  explicit Settings(BrowserView* view) : view_(view) {}

  void Update(content::WebContents* contents) {
    if (!contents) {
      if (page_ && page_->IsVisible()) {
        sheet()->Close();
        page_->Hide();
      }
      observation_.RemoveAllObservations();
      return;
    }
    if (owner_.get() != contents) {
      owner_ = contents->GetWeakPtr();
      page_ = std::make_unique<Overlay>(
          view_, std::make_unique<SettingsPage>(view_), "MoriSettings",
          Overlay::Layer::kPageContent);
    }
    const bool opening = !page_->IsVisible();
    auto* card = view_->GetActiveContentsWebView();
    if (!observation_.IsObservingSource(card)) {
      observation_.RemoveAllObservations();
      observation_.AddObservation(card);
      observation_.AddObservation(view_->contents_container());
      observation_.AddObservation(view_.get());
    }
    Place();
    if (opening) {
      sheet()->Open();
    }
  }

  void Appearance() { sheet()->ShowAppearance(); }

  void OnViewBoundsChanged(views::View*) override { Place(); }
  void OnViewIsDeleting(views::View* view) override {
    observation_.RemoveObservation(view);
  }

 private:
  SettingsPage* sheet() {
    return static_cast<SettingsPage*>(page_->contents());
  }

  void Place() {
    auto* card = view_->GetActiveContentsWebView();
    page_->Show(
        views::View::ConvertRectToTarget(card, view_, card->GetLocalBounds()));
  }

  raw_ptr<BrowserView> view_;
  base::WeakPtr<content::WebContents> owner_;
  std::unique_ptr<Overlay> page_;
  base::ScopedMultiSourceObservation<views::View, views::ViewObserver>
      observation_{this};
};

}  // namespace
}  // namespace mori

DEFINE_UI_CLASS_PROPERTY_TYPE(mori::Settings*)

namespace mori {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(Settings, kSettingsKey)
DEFINE_UI_CLASS_PROPERTY_KEY(bool, kOpenAppearance, false)
}  // namespace

void UpdateSettingsPage(BrowserView* view) {
  auto* contents = view->browser()->GetTabStripModel()->GetActiveWebContents();
  auto* settings = view->GetProperty(kSettingsKey);
  if (!contents || !view->GetWidget() || !view->contents_container() ||
      contents->GetLastCommittedURL() != GURL(kSettingsUrl) ||
      contents->GetVisibleURL() != GURL(kSettingsUrl)) {
    if (settings) {
      settings->Update(nullptr);
    }
    return;
  }
  if (!settings) {
    settings =
        view->SetProperty(kSettingsKey, std::make_unique<Settings>(view));
  }
  settings->Update(contents);
  if (view->GetProperty(kOpenAppearance)) {
    view->SetProperty(kOpenAppearance, false);
    settings->Appearance();
  }
}

namespace {
bool OpenSettingsTab(BrowserWindowInterface* browser, bool appearance) {
  if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    return false;
  }
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view || !view->GetWidget() || !view->contents_container()) {
    return false;
  }
  view->SetProperty(kOpenAppearance, appearance);
  auto* model = browser->GetTabStripModel();
  const GURL url(kSettingsUrl);
  for (int i = 0; i < model->count(); ++i) {
    if (model->GetWebContentsAt(i)->GetVisibleURL() == url) {
      if (i != model->active_index()) {
        model->ActivateTabAt(i);
      }
      UpdateSettingsPage(view);
      return true;
    }
  }
  chrome::AddTabAt(browser, url, IndexForNewTab(browser), true);
  return true;
}
}  // namespace

bool ShowSettings(BrowserWindowInterface* browser) {
  return OpenSettingsTab(browser, false);
}

void ShowThemeSettings(BrowserWindowInterface* browser) {
  OpenSettingsTab(browser, true);
}

}  // namespace mori
