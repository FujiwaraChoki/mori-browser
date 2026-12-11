// Mori's command bar. It lives in a child widget of the browser window (like
// Chromium's find bar), so it floats above the page, and asks Chromium's
// autocomplete for results: what was typed, history, bookmarks, search
// suggestions and open tabs.

#include "chrome/browser/ui/views/mori/mori_command_bar.h"
#include "chrome/browser/ui/views/mori/mori_typography.h"
#include "chrome/browser/ui/views/mori/mori_little.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/autocomplete/autocomplete_classifier_factory.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_provider_client.h"
#include "chrome/browser/autocomplete/chrome_autocomplete_scheme_classifier.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/window_metadata/window_metadata_controller.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/mori/mori_assistant.h"
#include "chrome/browser/ui/views/mori/mori_commands.h"
#include "chrome/browser/ui/views/mori/mori_icons.h"
#include "chrome/browser/ui/views/mori/mori_tab_names.h"
#include "chrome/browser/ui/views/mori/mori_folders.h"
#include "chrome/browser/ui/views/mori/mori_new_tab.h"
#include "chrome/browser/ui/views/mori/mori_overlay.h"
#include "chrome/browser/ui/views/mori/mori_settings.h"
#include "chrome/browser/ui/views/mori/mori_tab_list.h"
#include "chrome/browser/ui/views/mori/mori_style.h"
#include "chrome/browser/ui/views/theme_copying_widget.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/omnibox/browser/autocomplete_classifier.h"
#include "components/omnibox/browser/autocomplete_controller.h"
#include "components/omnibox/browser/autocomplete_input.h"
#include "components/omnibox/browser/autocomplete_match.h"
#include "components/omnibox/browser/autocomplete_match_type.h"
#include "components/omnibox/browser/autocomplete_result.h"
#include "components/omnibox/browser/favicon_cache.h"
#include "components/omnibox/browser/shortcuts_backend.h"
#include "chrome/browser/autocomplete/shortcuts_backend_factory.h"
#include "ui/base/window_open_disposition.h"
#include "ui/gfx/range/range.h"
#include "base/task/cancelable_task_tracker.h"
#include "components/history/core/browser/history_service.h"
#include "components/history/core/browser/history_types.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/class_property.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/text_elider.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/focus/focus_manager.h"
#include "chrome/browser/search_engines/template_url_service_factory.h"
#include "components/search_engines/template_url.h"
#include "components/search_engines/template_url_service.h"
#include "components/vector_icons/vector_icons.h"
#include "cc/paint/paint_flags.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/shadow_value.h"
#include "ui/gfx/skia_paint_util.h"
#include "ui/views/layout/flex_layout.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace mori {
namespace {

// Resolve Mori's internal addresses before Chromium's scheme classifier,
// which otherwise treats the unregistered mori:// scheme as a search query.
GURL InternalAddress(std::u16string_view text) {
  text = base::TrimWhitespace(text, base::TRIM_ALL);
  if (!base::StartsWith(text, u"mori://",
                        base::CompareCase::INSENSITIVE_ASCII)) {
    return GURL();
  }
  GURL url("chrome://" + base::UTF16ToUTF8(text.substr(7)));
  return url.is_valid() && url.has_host() ? url : GURL();
}

// Mori's launcher, itself measured from
// Zen's.
constexpr size_t kMaxResults = 10;
constexpr size_t kMaxCommands = 3;
// Before anything is typed (Mori): the other tabs, most recent
// first, then pages from history.
constexpr size_t kIdleRows = 8;
constexpr size_t kIdleTabs = 5;
// Zen's floating URL bar.
constexpr float kPanelRadius = kRadiusLauncher;
constexpr int kInputRowHeight = 62;
constexpr int kRowHeight = 45;
constexpr int kRowGap = 4;
constexpr int kIconSize = 16;
// Room around the panel for its shadow.
constexpr auto kShadowInsets = gfx::Insets::TLBR(32, 56, 88, 56);

struct BarColors {
  bool dark;
  SkColor panel;
  SkColor border;
  SkColor text;
  SkColor muted;
  SkColor highlight;
  SkColor highlight_text;
  SkColor hairline;
  SkColor chip;
  SkColor field_icon;
};

BarColors ColorsFor(const views::View* view) {
  const SkColor frame =
      view->GetColorProvider()->GetColor(ui::kColorFrameActive);
  const bool dark = color_utils::IsDark(frame);
  BarColors c;
  c.dark = dark;
  if (dark) {
    c.panel = SkColorSetRGB(0x18, 0x18, 0x18);
    c.border = SkColorSetRGB(0x4B, 0x4B, 0x4B);
    c.text = SkColorSetRGB(0xEE, 0xEE, 0xEF);
    c.muted = SkColorSetRGB(0xA0, 0xA1, 0xA2);
    c.highlight = SkColorSetRGB(0x3E, 0x4F, 0x64);
    c.highlight_text = c.text;
  } else {
    c.panel = SK_ColorWHITE;
    c.border = SkColorSetRGB(0xE2, 0xE2, 0xE2);
    c.text = SkColorSetRGB(0x1D, 0x1F, 0x22);
    c.muted = SkColorSetRGB(0x5A, 0x5C, 0x5E);
    c.highlight = kPrimaryLight;
    c.highlight_text = SK_ColorWHITE;
  }
  c.hairline = color_utils::AlphaBlend(c.text, c.panel, dark ? 0.08f : 0.07f);
  c.chip = color_utils::AlphaBlend(c.text, c.panel, 0.08f);
  c.field_icon = color_utils::AlphaBlend(c.text, c.panel, 0.55f);
  return c;
}

// One result: icon, title, " — source", and "Switch to Tab" for open tabs.
class ResultRow : public views::Button {
  METADATA_HEADER(ResultRow, views::Button)

 public:
  explicit ResultRow(PressedCallback callback)
      : views::Button(std::move(callback)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 12),
        12));
    layout->set_cross_axis_alignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = AddChildView(std::make_unique<views::ImageView>());
    icon_->SetImageSize(gfx::Size(kIconSize, kIconSize));

    auto* text = AddChildView(std::make_unique<views::View>());
    text->SetLayoutManager(std::make_unique<views::FlexLayout>())
        ->SetOrientation(views::LayoutOrientation::kHorizontal)
        .SetCrossAxisAlignment(views::LayoutAlignment::kCenter)
        .SetDefault(views::kMarginsKey, gfx::Insets::TLBR(0, 0, 0, 6));
    layout->SetFlexForView(text, 1);
    title_ = text->AddChildView(std::make_unique<views::Label>());
    title_->SetFontList(UiFont(gfx::Font::Weight::SEMIBOLD));
    title_->SetElideBehavior(gfx::ELIDE_TAIL);
    title_->SetProperty(
        views::kFlexBehaviorKey,
        views::FlexSpecification(views::MinimumFlexSizeRule::kScaleToZero,
                                 views::MaximumFlexSizeRule::kPreferred));
    dash_ = text->AddChildView(std::make_unique<views::Label>(u"\u2014"));
    dash_->SetFontList(UiFont(gfx::Font::Weight::NORMAL));
    source_ = text->AddChildView(std::make_unique<views::Label>());
    source_->SetFontList(UiFont(gfx::Font::Weight::NORMAL));
    source_->SetElideBehavior(gfx::ELIDE_TAIL);
    source_->SetMaximumWidthSingleLine(320);

    tab_ = AddChildView(std::make_unique<views::View>());
    auto* tab_layout = tab_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 8));
    tab_layout->set_cross_axis_alignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    tab_label_ = tab_->AddChildView(std::make_unique<views::Label>(u"Switch to Tab"));
    tab_label_->SetFontList(UiFont(gfx::Font::Weight::SEMIBOLD));
    tab_arrow_ = tab_->AddChildView(std::make_unique<views::ImageView>());
    tab_arrow_->SetPreferredSize(gfx::Size(20, 20));

    // A command's shortcut, as Mori's rows show it.
    shortcut_ = AddChildView(std::make_unique<views::Label>());
    shortcut_->SetFontList(UiFont(gfx::Font::Weight::NORMAL));

    SetPreferredSize(gfx::Size(0, kRowHeight));
    SetFocusBehavior(FocusBehavior::NEVER);
  }

  void SetContent(const ui::ImageModel& icon,
                  const std::u16string& title,
                  const std::u16string& source,
                  bool tab,
                  const std::u16string& shortcut,
                  bool accent_icon = false) {
    icon_model_ = icon;
    accent_icon_ = accent_icon;
    shortcut_->SetText(shortcut);
    shortcut_->SetVisible(!shortcut.empty());
    title_->SetText(title);
    SetTooltipText(source.empty() ? title : title + u" — " + source);
    source_->SetText(source);
    dash_->SetVisible(!source.empty());
    source_->SetVisible(!source.empty());
    tab_->SetVisible(tab);
    SetAccessibleName(source.empty() ? title : title + u", " + source);
    ApplyColors();
  }

  void SetHighlighted(bool highlighted) {
    if (highlighted_ == highlighted) {
      return;
    }
    highlighted_ = highlighted;
    ApplyColors();
    SchedulePaint();
  }

  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    ApplyColors();
  }

  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!highlighted_) {
      return;
    }
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(ColorsFor(this).highlight);
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 8, flags);
  }

 private:
  void ApplyColors() {
    if (!GetColorProvider()) {
      return;
    }
    const BarColors c = ColorsFor(this);
    const SkColor background = highlighted_ ? c.highlight : c.panel;
    const SkColor title = highlighted_ ? c.highlight_text : c.text;
    const SkColor secondary =
        highlighted_ ? color_utils::AlphaBlend(c.highlight_text, c.highlight, 0.9f)
                     : c.muted;
    // Labels don't inherit our painted row background. Give readability
    // correction the actual surface, or it turns white selection text grey
    // because it assumes the row is still on the white panel.
    for (views::Label* label :
         {title_, dash_, source_, tab_label_, shortcut_}) {
      label->SetBackgroundColor(background);
    }
    title_->SetEnabledColor(title);
    dash_->SetEnabledColor(secondary);
    source_->SetEnabledColor(secondary);
    tab_label_->SetEnabledColor(secondary);
    shortcut_->SetEnabledColor(secondary);
    tab_arrow_->SetImage(ui::ImageModel::FromVectorIcon(
        vector_icons::kArrowForwardIcon, secondary, 12));
    const SkColor chip = highlighted_
                             ? color_utils::AlphaBlend(title, background, 0.12f)
                             : c.chip;
    tab_arrow_->SetBackground(views::CreateRoundedRectBackground(chip, 4));
    if (icon_model_.IsVectorIcon()) {
      // Ask Assistant's sparkles are in Mori's blue, as in Mori.
      const SkColor accent = c.dark ? kPrimaryDark : kPrimaryLight;
      icon_->SetImage(ui::ImageModel::FromVectorIcon(
          *icon_model_.GetVectorIcon().vector_icon(),
          accent_icon_ && !highlighted_ ? accent : title, kIconSize));
    } else {
      icon_->SetImage(icon_model_);
    }
  }

  bool highlighted_ = false;
  bool accent_icon_ = false;
  ui::ImageModel icon_model_;
  raw_ptr<views::ImageView> icon_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> dash_ = nullptr;
  raw_ptr<views::Label> source_ = nullptr;
  raw_ptr<views::View> tab_ = nullptr;
  raw_ptr<views::Label> tab_label_ = nullptr;
  raw_ptr<views::ImageView> tab_arrow_ = nullptr;
  raw_ptr<views::Label> shortcut_ = nullptr;
};

BEGIN_METADATA(ResultRow)
END_METADATA

// The text field closes the bar when it loses focus, e.g. on a click into
// the page, and keeps Tab.
class CommandField : public views::Textfield {
  METADATA_HEADER(CommandField, views::Textfield)

 public:
  explicit CommandField(base::RepeatingClosure on_blur)
      : on_blur_(std::move(on_blur)) {}

  void OnBlur() override {
    views::Textfield::OnBlur();
    on_blur_.Run();
  }

  // Tab asks the assistant instead of moving focus.
  bool SkipDefaultKeyEventProcessing(const ui::KeyEvent& event) override {
    return event.key_code() == ui::VKEY_TAB ||
           views::Textfield::SkipDefaultKeyEventProcessing(event);
  }

 private:
  base::RepeatingClosure on_blur_;
};

BEGIN_METADATA(CommandField)
END_METADATA

class CommandBar : public views::View,
                   public views::TextfieldController,
                   public views::ViewObserver,
                   public AutocompleteController::Observer {
  METADATA_HEADER(CommandBar, views::View)

 public:
  explicit CommandBar(BrowserView* browser_view)
      : browser_view_(browser_view),
        profile_(browser_view->browser()->GetProfile()),
        favicon_cache_(
            FaviconServiceFactory::GetForProfile(
                profile_, ServiceAccessType::EXPLICIT_ACCESS),
            HistoryServiceFactory::GetForProfile(
                profile_, ServiceAccessType::EXPLICIT_ACCESS)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical));
    SetBorder(views::CreateEmptyBorder(kShadowInsets));

    // The search field: icon, 17px text.
    auto* input_row = AddChildView(std::make_unique<views::View>());
    auto* input_layout =
        input_row->SetLayoutManager(std::make_unique<views::BoxLayout>(
            views::BoxLayout::Orientation::kHorizontal,
            gfx::Insets::VH(0, 20), 14));
    input_layout->set_cross_axis_alignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    input_row->SetPreferredSize(gfx::Size(0, kInputRowHeight));
    search_icon_ = input_row->AddChildView(std::make_unique<views::ImageView>());
    search_icon_->SetImageSize(gfx::Size(kIconSize, kIconSize));
    field_ = input_row->AddChildView(std::make_unique<CommandField>(
        base::BindRepeating(&CommandBar::OnFieldBlurred,
                            weak_factory_.GetWeakPtr())));
    input_layout->SetFlexForView(field_, 1);
    field_->SetController(this);
    field_->SetBackgroundEnabled(false);
    field_->SetBorder(nullptr);
    field_->SetPlaceholderText(u"Search or enter address, > actions, @tabs, @history, @spaces");
    field_->SetFontList(UiFont(gfx::Font::Weight::NORMAL));
    field_->SetTextColorId(kColorOmniboxText);
    field_->SetPlaceholderTextColorId(kColorOmniboxResultsTextDimmed);
    field_->GetViewAccessibility().SetName(u"Command bar");

    // Once something is typed: "Tab  Ask Assistant", as in Mori.
    ask_hint_ = input_row->AddChildView(std::make_unique<views::View>());
    auto* hint_layout =
        ask_hint_->SetLayoutManager(std::make_unique<views::BoxLayout>(
            views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    hint_layout->set_cross_axis_alignment(
        views::BoxLayout::CrossAxisAlignment::kCenter);
    tab_key_ = ask_hint_->AddChildView(std::make_unique<views::Label>(u"Tab"));
    tab_key_->SetFontList(UiCaptionFont(gfx::Font::Weight::MEDIUM));
    tab_key_->SetBorder(views::CreateEmptyBorder(
        gfx::Insets::VH(kKeyCapPaddingV, kKeyCapPaddingH)));
    ask_label_ =
        ask_hint_->AddChildView(std::make_unique<views::Label>(u"Ask Assistant"));
    ask_label_->SetFontList(UiFont(gfx::Font::Weight::NORMAL));
    ask_hint_->SetVisible(false);

    // A hairline, then the results.
    hairline_ = AddChildView(std::make_unique<views::View>());
    hairline_->SetPreferredSize(gfx::Size(0, 1));
    results_ = AddChildView(std::make_unique<views::View>());
    results_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(8), kRowGap));

    controller_ = std::make_unique<AutocompleteController>(
        std::make_unique<ChromeAutocompleteProviderClient>(profile_),
        // Not Chromium's unscoped open-tab provider: it is made for the
        // @tabs keyword, lets every open tab be the default match, and
        // absorbs the history match for the same page, completion and all.
        // Chromium marks matches open in a tab anyway (has_tab_match).
        AutocompleteControllerConfig{
            .provider_types =
                AutocompleteClassifier::DefaultOmniboxProviders()});
    controller_observation_.Observe(controller_.get());
    browser_view_observation_.Observe(browser_view_);
  }

  ~CommandBar() override = default;

  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    const BarColors c = ColorsFor(this);
    search_icon_->SetImage(ui::ImageModel::FromVectorIcon(
        vector_icons::kSearchIcon, c.field_icon, kIconSize));
    hairline_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 10)));
    hairline_->SetBackground(views::CreateSolidBackground(c.hairline));
    tab_key_->SetEnabledColor(c.muted);
    tab_key_->SetBackground(
        views::CreateRoundedRectBackground(c.chip, kRadiusChip));
    ask_label_->SetEnabledColor(c.muted);
  }

  // The panel: #181818 (white in light mode) with a 1px edge and Mori's
  // two shadows, a wide soft one and a close one.
  void OnPaintBackground(gfx::Canvas* canvas) override {
    const BarColors c = ColorsFor(this);
    const gfx::RectF panel(GetContentsBounds());
    {
      cc::PaintFlags shadow;
      shadow.setAntiAlias(true);
      shadow.setColor(c.panel);
      shadow.setLooper(gfx::CreateShadowDrawLooper(
          {gfx::ShadowValue(gfx::Vector2d(0, 24), 110,
                            SkColorSetA(SK_ColorBLACK, c.dark ? 64 : 28)),
           gfx::ShadowValue(gfx::Vector2d(0, 4), 14,
                            SkColorSetA(SK_ColorBLACK, c.dark ? 77 : 26))}));
      canvas->DrawRoundRect(panel, kPanelRadius, shadow);
    }
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(c.panel);
    canvas->DrawRoundRect(panel, kPanelRadius, fill);
    cc::PaintFlags edge;
    edge.setAntiAlias(true);
    edge.setStyle(cc::PaintFlags::kStroke_Style);
    edge.setStrokeWidth(1);
    edge.setColor(c.border);
    gfx::RectF edge_rect = panel;
    edge_rect.Inset(0.5f);
    canvas->DrawRoundRect(edge_rect, kPanelRadius - 0.5f, edge);
  }

  void Show(CommandBarMode mode) {
    mode_ = mode;
    std::u16string text;
    content::WebContents* contents =
        browser_view_->browser()->GetTabStripModel()->GetActiveWebContents();
    if (mode == CommandBarMode::kCurrentTab && contents &&
        !IsNewTabPage(contents->GetVisibleURL())) {
      text = base::UTF8ToUTF16(contents->GetVisibleURL().spec());
    }
    if (mode == CommandBarMode::kSpaces) {
      text = u"@spaces ";
    }
    user_text_ = text;
    inline_text_.clear();
    allow_inline_ = false;
    field_->SetText(text);
    if (mode == CommandBarMode::kSpaces) {
      field_->SetSelectedRange(gfx::Range(text.size()));
      selected_ = 0;
      ask_hint_->SetVisible(false);
      SearchLocal();
    } else {
      field_->SelectAll(false);
      ask_hint_->SetVisible(!text.empty());
      ShowIdle();
    }
    GetWidget()->StackAtTop();
    GetWidget()->Show();
    field_->RequestFocus();
  }

  void Hide() {
    if (!GetWidget()->IsVisible()) {
      return;
    }
    controller_->Stop(AutocompleteStopReason::kClobbered);
    GetWidget()->Hide();
  }

  // views::TextfieldController:
  void OnBeforeUserAction(views::Textfield* sender) override {
    before_text_ = std::u16string(field_->GetText());
    before_selection_ = field_->GetSelectedRange();
  }

  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override {
    // As in Chromium's address bar: complete inline only while typing at the
    // end of the text. After a deletion, Backspace over a completion
    // included, completing would put back what was just removed.
    const gfx::Range selection = field_->GetSelectedRange();
    const bool deleted = new_contents.size() < before_text_.size() &&
                         selection.GetMin() <= before_selection_.GetMin();
    allow_inline_ = !deleted && selection.is_empty() &&
                    selection.end() == new_contents.size() &&
                    !field_->IsIMEComposing();
    user_text_ = new_contents;
    inline_text_.clear();
    before_text_ = new_contents;
    before_selection_ = selection;
    selected_ = 0;
    ask_hint_->SetVisible(!new_contents.empty() && !LocalQuery());
    StartAutocomplete();
  }

  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override {
    if (key_event.type() != ui::EventType::kKeyPressed) {
      return false;
    }
    switch (key_event.key_code()) {
      case ui::VKEY_ESCAPE:
        Hide();
        return true;
      case ui::VKEY_RETURN:
        if (key_event.IsControlDown() && !TypedText().empty() && !LocalQuery()) {
          OpenWithCom(DispositionFor(key_event));
        } else {
          OpenSelected(DispositionFor(key_event));
        }
        return true;
      case ui::VKEY_DOWN:
        MoveSelection(1);
        return true;
      case ui::VKEY_UP:
        MoveSelection(-1);
        return true;
      case ui::VKEY_PRIOR:
        SelectRow(0);
        return true;
      case ui::VKEY_NEXT:
        SelectRow(VisibleMatches() - 1);
        return true;
      // Shift+Delete forgets the highlighted page, as in Chromium.
      case ui::VKEY_DELETE:
        return key_event.IsShiftDown() && DeleteSelected();
      // Tab asks the assistant about what's typed (Mori).
      case ui::VKEY_TAB:
        if (!key_event.IsShiftDown() && !TypedText().empty() && !LocalQuery()) {
          Ask();
        }
        return true;
      default:
        return false;
    }
  }

  // AutocompleteController::Observer:
  void OnResultChanged(AutocompleteController* controller,
                       bool default_match_changed) override {
    if (idle_ || LocalQuery()) {
      return;
    }
    // Results arrive in several passes. Keep a row picked with the arrow
    // keys picked, even when it moves.
    const std::u16string picked = selected_ > 0 ? RowKey(selected_) : u"";
    UpdateInlineAutocompletion();
    RebuildMatches();
    if (!picked.empty()) {
      selected_ = 0;
      for (int i = 0; i < VisibleMatches(); ++i) {
        if (RowKey(i) == picked) {
          selected_ = i;
          break;
        }
      }
    }
    selected_ = std::min(selected_, std::max<int>(0, VisibleMatches() - 1));
    UpdateResults();
    UpdateBounds();
  }

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* observed_view) override {
    if (GetWidget() && GetWidget()->IsVisible()) {
      UpdateBounds();
    }
  }

 private:
  // One row of results, in display order.
  struct Row {
    enum class Kind { kCommand, kMatch, kAsk };
    Kind kind;
    // Into `commands_` or `matches_`.
    size_t index = 0;
  };

  // Alt+Enter opens in a new tab, Shift+Enter in a new window, as in
  // Chromium's address bar.
  static std::optional<WindowOpenDisposition> DispositionFor(
      const ui::KeyEvent& event) {
    if (event.IsAltDown()) {
      return WindowOpenDisposition::kNewForegroundTab;
    }
    if (event.IsShiftDown()) {
      return WindowOpenDisposition::kNewWindow;
    }
    return std::nullopt;
  }

  // What the user typed, without the completion still selected after it.
  std::u16string TypedText() const {
    std::u16string text(field_->GetText());
    if (!inline_text_.empty() && text == user_text_ + inline_text_ &&
        field_->GetSelectedRange() ==
            gfx::Range(text.size(), user_text_.size())) {
      return user_text_;
    }
    return text;
  }

  bool LocalQuery() const {
    return user_text_ == u"@spaces" || user_text_.starts_with(u"@spaces ") ||
           user_text_.starts_with(u">") || user_text_ == u"@tabs" ||
           user_text_.starts_with(u"@tabs ") || user_text_ == u"@history" ||
           user_text_.starts_with(u"@history ");
  }

  // Spaces use Chromium's named windows, so tab, folder, and favorite
  // ownership and crash restoration stay with the existing session model.
  void SearchSpaces(BrowserWindowInterface* browser) {
    const std::u16string name(base::TrimWhitespace(
        std::u16string_view(user_text_).substr(7), base::TRIM_ALL));
    ProfileBrowserCollection::GetForProfile(browser->GetProfile())
        ->ForEach(
            [&](BrowserWindowInterface* target) {
              if (target == browser || target->IsDeleteScheduled() ||
                  target->GetProfile() != browser->GetProfile() ||
                  target->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
                return true;
              }
              auto* metadata = WindowMetadataController::From(target);
              if (!metadata) {
                return true;
              }
              auto title = base::UTF8ToUTF16(metadata->user_title());
              if (title.empty()) {
                title = metadata->GetWindowTitleForCurrentTab(false);
              }
              if (FuzzyMatch(title, name)) {
                commands_.push_back(
                    {title, &LucideIcon("layers"), u"Switch",
                     base::BindRepeating(
                         [](base::WeakPtr<BrowserWindowInterface> b) {
                           if (b && !b->IsDeleteScheduled()) {
                             b->GetWindow()->Show();
                             b->GetWindow()->Activate();
                           }
                         },
                         target->GetWeakPtr())});
              }
              return commands_.size() < kMaxResults - 2;
            },
            BrowserCollection::Order::kActivation);
    commands_.push_back(
        {name.empty() ? u"New Space…" : u"New Space · " + name,
         &LucideIcon("plus"), u"",
         base::BindRepeating(
             [](BrowserWindowInterface* source, const std::u16string& name) {
               auto* target = CreateBrowserWindow(
                   BrowserWindowCreateParams(source->GetProfile(), true));
               if (!target) {
                 return;
               }
               chrome::NewTab(target, NewTabTypes::kNewTabCommand);
               target->GetWindow()->Show();
               if (name.empty()) {
                 chrome::ExecuteCommand(target, IDC_NAME_WINDOW);
               } else if (auto* metadata =
                              WindowMetadataController::From(target)) {
                 metadata->SetWindowUserTitle(base::UTF16ToUTF8(name));
               }
             },
             browser, name)});
    commands_.push_back({u"Rename Current Space…", &LucideIcon("pencil"), u"",
                         base::BindRepeating(
                             [](BrowserWindowInterface* b) {
                               chrome::ExecuteCommand(b, IDC_NAME_WINDOW);
                             },
                             browser)});
  }

  // Local scopes bypass the network suggestion providers and URL classifier.
  void SearchLocal() {
    controller_->Stop(AutocompleteStopReason::kClobbered);
    history_tracker_.TryCancelAll();
    matches_.clear();
    commands_.clear();
    rows_data_.clear();
    has_default_ = false;
    idle_ = false;
    auto* browser = browser_view_->browser();
    if (user_text_.starts_with(u"@spaces")) {
      SearchSpaces(browser);
    } else if (user_text_.starts_with(u"@history")) {
      if (auto* service = HistoryServiceFactory::GetForProfile(
              profile_, ServiceAccessType::EXPLICIT_ACCESS)) {
        history::QueryOptions options;
        options.max_count = kIdleRows * 2;
        options.duplicate_policy = history::QueryOptions::REMOVE_ALL_DUPLICATES;
        service->QueryHistory(
            std::u16string(base::TrimWhitespace(
                std::u16string_view(user_text_).substr(8), base::TRIM_ALL)),
            options,
            base::BindOnce(&CommandBar::OnIdleHistory,
                           weak_factory_.GetWeakPtr()),
            &history_tracker_);
      }
    } else if (user_text_.starts_with(u">")) {
      commands_ = MatchCommands(browser, user_text_,
                                std::numeric_limits<size_t>::max());
      std::ranges::stable_sort(commands_, [this](const auto& a, const auto& b) {
        if (a.match != b.match) {
          return a.match < b.match;
        }
        return std::ranges::find(recent_, a.title) <
               std::ranges::find(recent_, b.title);
      });
      if (commands_.size() > kMaxResults) {
        commands_.resize(kMaxResults);
      }
    } else {
      auto* model = browser->GetTabStripModel();
      for (int i = 0; i < model->count() && commands_.size() < kMaxResults;
           ++i) {
        auto* tab = model->GetTabAtIndex(i);
        auto* contents = tab->GetContents();
        auto title = GetTabName(contents).value_or(contents->GetTitle());
        if (auto folder = GetTabFolder(tab)) {
          title = folder->name + u" / " + title;
        }
        const auto& url = contents->GetLastCommittedURL();
        if (!FuzzyMatch(title + u" " + base::UTF8ToUTF16(url.spec()),
                        std::u16string_view(user_text_).substr(5))) {
          continue;
        }
        commands_.push_back(
            {title.empty() ? base::UTF8ToUTF16(url.spec()) : title,
             &LucideIcon("app-window"), base::UTF8ToUTF16(url.host()),
             base::BindRepeating(
                 [](BrowserWindowInterface* browser, tabs::TabHandle handle) {
                   auto* model = browser->GetTabStripModel();
                   if (auto* tab = handle.Get()) {
                     int index = model->GetIndexOfTab(tab);
                     if (index != TabStripModel::kNoTab) {
                       model->ActivateTabAt(index);
                     }
                   }
                 },
                 browser, tab->GetHandle())});
      }
    }
    for (size_t i = 0; i < commands_.size(); ++i) {
      rows_data_.push_back({Row::Kind::kCommand, i});
    }
    UpdateResults();
    UpdateBounds();
  }

  void StartAutocomplete(const std::string& desired_tld = std::string()) {
    const std::u16string text = user_text_;
    if (LocalQuery()) {
      SearchLocal();
      return;
    }
    if (InternalAddress(text).is_valid()) {
      controller_->Stop(AutocompleteStopReason::kClobbered);
      history_tracker_.TryCancelAll();
      idle_ = false;
      input_is_url_ = true;
      RebuildMatches();
      UpdateResults();
      UpdateBounds();
      return;
    }
    if (auto* service = TemplateURLServiceFactory::GetForProfile(profile_)) {
      if (const TemplateURL* engine = service->GetDefaultSearchProvider()) {
        engine_name_ = engine->short_name();
      }
    }
    if (text.empty()) {
      ShowIdle();
      return;
    }
    idle_ = false;
    AutocompleteInput input(text, text.size(), desired_tld,
                            metrics::OmniboxEventProto::OTHER,
                            ChromeAutocompleteSchemeClassifier(profile_));
    input.set_prevent_inline_autocomplete(!allow_inline_ ||
                                          !desired_tld.empty());
    content::WebContents* contents =
        browser_view_->browser()->GetTabStripModel()->GetActiveWebContents();
    if (mode_ == CommandBarMode::kCurrentTab && contents) {
      input.set_current_url(contents->GetVisibleURL());
    }
    input_is_url_ = input.type() == metrics::OmniboxInputType::URL;
    controller_->Start(input);
  }

  // Shows Chromium's completion of what was typed after the caret, selected,
  // as its address bar does: "chat" becomes "chat[gpt.com]", and Enter opens
  // chatgpt.com. Only while the field still shows exactly what the bar put
  // there, so it never overwrites the user's own edits or caret.
  void UpdateInlineAutocompletion() {
    std::u16string completion;
    if (allow_inline_ && !field_->IsIMEComposing()) {
      if (const AutocompleteMatch* match =
              controller_->result().default_match()) {
        completion = match->inline_autocompletion;
      }
    }
    if (completion == inline_text_) {
      return;
    }
    const size_t typed = user_text_.size();
    const gfx::Range shown =
        inline_text_.empty() ? gfx::Range(typed)
                             : gfx::Range(typed + inline_text_.size(), typed);
    if (field_->GetText() != user_text_ + inline_text_ ||
        field_->GetSelectedRange() != shown) {
      return;
    }
    inline_text_ = completion;
    field_->SetText(user_text_ + inline_text_);
    field_->SetSelectedRange(gfx::Range(typed + inline_text_.size(), typed));
  }

  // Nothing typed yet: recent tabs and pages, none highlighted.
  void ShowIdle() {
    controller_->Stop(AutocompleteStopReason::kClobbered);
    history_tracker_.TryCancelAll();
    idle_ = true;
    selected_ = -1;
    inline_text_.clear();
    has_default_ = false;
    commands_.clear();
    matches_.clear();
    rows_data_.clear();
    BrowserWindowInterface* browser = browser_view_->browser();
    TabStripModel* model = browser->GetTabStripModel();
    std::vector<tabs::TabInterface*> tabs;
    for (int i = 0; i < model->count(); ++i) {
      tabs::TabInterface* tab = model->GetTabAtIndex(i);
      const GURL& url = tab->GetContents()->GetLastCommittedURL();
      if (tab != model->GetActiveTab() && url.SchemeIsHTTPOrHTTPS()) {
        tabs.push_back(tab);
      }
    }
    std::ranges::stable_sort(tabs, [](tabs::TabInterface* a,
                                      tabs::TabInterface* b) {
      return a->GetContents()->GetLastActiveTimeTicks() >
             b->GetContents()->GetLastActiveTimeTicks();
    });
    for (tabs::TabInterface* tab : tabs) {
      if (matches_.size() == kIdleTabs) {
        break;
      }
      content::WebContents* contents = tab->GetContents();
      // Several tabs on one page are one row: the most recent one.
      if (std::ranges::any_of(matches_, [&](const AutocompleteMatch& m) {
            return m.destination_url == contents->GetLastCommittedURL();
          })) {
        continue;
      }
      AddIdleMatch(omnibox::AutocompleteMatchType::kOpenTab,
                   contents->GetLastCommittedURL(), contents->GetTitle());
    }
    UpdateResults();
    UpdateBounds();
    if (history::HistoryService* history = HistoryServiceFactory::GetForProfile(
            profile_, ServiceAccessType::EXPLICIT_ACCESS)) {
      history::QueryOptions options;
      options.max_count = kIdleRows * 2;
      options.duplicate_policy = history::QueryOptions::REMOVE_ALL_DUPLICATES;
      history->QueryHistory(u"", options,
                            base::BindOnce(&CommandBar::OnIdleHistory,
                                           weak_factory_.GetWeakPtr()),
                            &history_tracker_);
    }
  }

  void AddIdleMatch(omnibox::AutocompleteMatchType type,
                    const GURL& url,
                    const std::u16string& title) {
    AutocompleteMatch match(nullptr, 0, false, type);
    match.destination_url = url;
    match.contents = base::UTF8ToUTF16(url.spec());
    match.description = title;
    match.transition = ui::PAGE_TRANSITION_TYPED;
    rows_data_.push_back({Row::Kind::kMatch, matches_.size()});
    matches_.push_back(std::move(match));
  }

  void OnIdleHistory(history::QueryResults results) {
    if (!idle_ && !user_text_.starts_with(u"@history")) {
      return;
    }
    for (const history::URLResult& result : results) {
      if (matches_.size() == kIdleRows) {
        break;
      }
      const GURL url = result.url();
      const bool listed = std::ranges::any_of(
          matches_, [&](const AutocompleteMatch& m) {
            return m.destination_url == url;
          });
      content::WebContents* contents =
          browser_view_->browser()->GetTabStripModel()->GetActiveWebContents();
      if (listed || !url.SchemeIsHTTPOrHTTPS() ||
          (contents && contents->GetLastCommittedURL() == url)) {
        continue;
      }
      AddIdleMatch(omnibox::AutocompleteMatchType::kHistoryUrl, url, result.title());
    }
    UpdateResults();
    UpdateBounds();
  }

  int VisibleMatches() const { return static_cast<int>(rows_data_.size()); }

  // Identifies a row across result passes.
  std::u16string RowKey(int index) const {
    const Row& row = rows_data_[index];
    if (row.kind == Row::Kind::kAsk) {
      return u"ask";
    }
    if (row.kind == Row::Kind::kCommand) {
      return u"command:" + commands_[row.index].title;
    }
    const AutocompleteMatch& match = matches_[row.index];
    return (SwitchesToTab(row) ? u"tab:" : u"page:") +
           base::UTF8ToUTF16(match.destination_url.spec());
  }

  bool IsDefaultRow(const Row& row) const {
    return row.kind == Row::Kind::kMatch && has_default_ && row.index == 0;
  }

  // Open-tab rows switch to their tab. Chromium's default match, the one
  // Enter opens, loads the page even when another tab shows it.
  bool SwitchesToTab(const Row& row) const {
    if (row.kind != Row::Kind::kMatch) {
      return false;
    }
    const AutocompleteMatch& match = matches_[row.index];
    return match.type == omnibox::AutocompleteMatchType::kOpenTab ||
           (!IsDefaultRow(row) && match.has_tab_match.value_or(false));
  }

  // The rows in display order. Enter opens the first, which is Chromium's
  // default match: it already decides between an address, a page from
  // history (completed inline) and a search, the way its address bar does.
  // A command only goes first when its whole name was typed ("settings")
  // and nothing was completed inline; partial matches follow the default,
  // and keyword matches ("chat" for Assistant) come after the pages.
  void RebuildMatches() {
    matches_.clear();
    commands_.clear();
    rows_data_.clear();
    has_default_ = false;
    if (user_text_.empty()) {
      return;
    }
    const GURL internal_url = InternalAddress(user_text_);
    if (internal_url.is_valid()) {
      AutocompleteMatch match(nullptr, 0, true,
                              omnibox::AutocompleteMatchType::kUrlWhatYouTyped);
      match.destination_url = internal_url;
      match.contents = user_text_;
      match.description = internal_url.host() == "settings"
                              ? u"Mori Settings"
                              : base::UTF8ToUTF16(internal_url.host());
      match.transition = ui::PAGE_TRANSITION_TYPED;
      matches_.push_back(std::move(match));
      has_default_ = true;
      rows_data_.push_back({Row::Kind::kMatch, 0});
      return;
    }
    // Mori offers to ask the assistant about anything but an address.
    const bool ask = !input_is_url_;
    if (!input_is_url_) {
      commands_ =
          MatchCommands(browser_view_->browser(), user_text_, kMaxCommands);
    }
    const AutocompleteResult& result = controller_->result();
    const AutocompleteMatch* default_match = result.default_match();
    if (default_match && default_match->destination_url.is_valid()) {
      matches_.push_back(*default_match);
      has_default_ = true;
      // Enter loads the default page. When a tab already shows it, the next
      // row switches to that tab, as in Firefox and Zen.
      if (default_match->has_tab_match.value_or(false)) {
        AutocompleteMatch tab = *default_match;
        tab.type = omnibox::AutocompleteMatchType::kOpenTab;
        tab.inline_autocompletion.clear();
        matches_.push_back(std::move(tab));
      }
    }
    const size_t room = kMaxResults - commands_.size() - (ask ? 1 : 0);
    for (const AutocompleteMatch& match : result) {
      if (matches_.size() >= room) {
        break;
      }
      if (&match != default_match && match.destination_url.is_valid() &&
          !(default_match &&
            match.destination_url == default_match->destination_url)) {
        matches_.push_back(match);
      }
    }
    auto add_commands = [&](CommandMatch kind) {
      for (size_t i = 0; i < commands_.size(); ++i) {
        if (commands_[i].match == kind) {
          rows_data_.push_back({Row::Kind::kCommand, i});
        }
      }
    };
    if (inline_text_.empty()) {
      add_commands(CommandMatch::kExact);
    }
    size_t next = 0;
    if (has_default_) {
      rows_data_.push_back({Row::Kind::kMatch, next++});
    }
    if (!inline_text_.empty()) {
      add_commands(CommandMatch::kExact);
    }
    add_commands(CommandMatch::kTitle);
    for (; next < matches_.size(); ++next) {
      rows_data_.push_back({Row::Kind::kMatch, next});
    }
    add_commands(CommandMatch::kKeyword);
    if (ask) {
      rows_data_.push_back({Row::Kind::kAsk});
    }
  }

  void UpdateResults() {
    const int count = VisibleMatches();
    while (static_cast<int>(rows_.size()) < count) {
      const int index = rows_.size();
      rows_.push_back(results_->AddChildView(std::make_unique<ResultRow>(
          base::BindRepeating(&CommandBar::OpenRow, base::Unretained(this),
                              index, std::optional<WindowOpenDisposition>()))));
    }
    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
      ResultRow* row = rows_[i];
      row->SetVisible(i < count);
      if (i >= count) {
        continue;
      }
      row->SetHighlighted(i == selected_);
      const Row& data = rows_data_[i];
      if (data.kind == Row::Kind::kAsk) {
        row->SetContent(ui::ImageModel::FromVectorIcon(LucideIcon("sparkles")),
                        TypedText(), u"Ask Assistant", false, u"",
                        /*accent_icon=*/true);
        continue;
      }
      if (data.kind == Row::Kind::kCommand) {
        const CommandItem& command = commands_[data.index];
        row->SetContent(ui::ImageModel::FromVectorIcon(*command.icon),
                        command.title, user_text_.starts_with(u"@tabs") ? u"Switch to tab" : u"Action",
                        false, command.shortcut);
        continue;
      }
      const AutocompleteMatch& match = matches_[data.index];
      const bool search = AutocompleteMatch::IsSearchType(match.type);
      ui::ImageModel icon = ui::ImageModel::FromVectorIcon(
          match.GetVectorIcon(/*is_bookmark=*/false));
      if (!search) {
        const gfx::Image favicon = favicon_cache_.GetFaviconForPageUrl(
            match.destination_url,
            base::BindOnce(&CommandBar::OnFaviconFetched,
                           weak_factory_.GetWeakPtr()));
        if (!favicon.IsEmpty()) {
          icon = ui::ImageModel::FromImage(favicon);
        }
      }
      // As Mori: a search shows the query (and, for what was typed, the
      // engine); a page shows its title and host.
      std::u16string title;
      std::u16string source;
      if (search) {
        title = match.contents;
        if (match.type == omnibox::AutocompleteMatchType::kSearchWhatYouTyped &&
            !engine_name_.empty()) {
          source = u"Search with " + engine_name_;
        }
      } else {
        std::u16string host = base::UTF8ToUTF16(match.destination_url.host());
        if (host.starts_with(u"www.")) {
          host = host.substr(4);
        }
        title = match.description.empty() ? host : match.description;
        if (title != host) {
          source = host;
        }
      }
      row->SetContent(icon, title, source, SwitchesToTab(data), u"");
    }
    const bool has_rows = count > 0;
    hairline_->SetVisible(has_rows);
    results_->SetVisible(has_rows);
  }

  void OnFaviconFetched(const gfx::Image& image) { UpdateResults(); }

  void MoveSelection(int delta) {
    const int count = VisibleMatches();
    if (count == 0) {
      return;
    }
    SelectRow(selected_ < 0 ? (delta > 0 ? 0 : count - 1)
                            : (selected_ + delta + count) % count);
  }

  void SelectRow(int index) {
    if (index < 0 || index >= VisibleMatches()) {
      return;
    }
    selected_ = index;
    UpdateResults();
  }

  void OpenSelected(std::optional<WindowOpenDisposition> disposition) {
    if (selected_ >= 0 && selected_ < VisibleMatches()) {
      OpenRow(selected_, disposition);
      return;
    }
    if (LocalQuery()) {
      return;
    }
    // Nothing highlighted: the untouched address from Ctrl+L loads again, as
    // in Chromium, and an empty field closes the bar.
    const std::u16string text(
        base::TrimWhitespace(field_->GetText(), base::TRIM_ALL));
    if (text.empty()) {
      Hide();
      return;
    }
    AutocompleteMatch match;
    if (AutocompleteClassifier* classifier =
            AutocompleteClassifierFactory::GetForProfile(profile_)) {
      classifier->Classify(text, false, false,
                           metrics::OmniboxEventProto::OTHER, &match, nullptr);
    }
    if (match.destination_url.is_valid()) {
      Load(match, /*switch_to_tab=*/false, disposition);
    }
  }

  // Ctrl+Enter adds www. and .com, as in Chromium: "example" opens
  // www.example.com.
  void OpenWithCom(std::optional<WindowOpenDisposition> disposition) {
    user_text_ = TypedText();
    inline_text_.clear();
    allow_inline_ = false;
    field_->SetText(user_text_);
    StartAutocomplete("com");
    const AutocompleteMatch* match = controller_->result().default_match();
    if (match && match->destination_url.is_valid()) {
      const AutocompleteMatch copy = *match;
      Load(copy, /*switch_to_tab=*/false, disposition);
    }
  }

  void OpenRow(int index, std::optional<WindowOpenDisposition> disposition) {
    if (index < 0 || index >= VisibleMatches()) {
      return;
    }
    const Row row = rows_data_[index];
    if (row.kind == Row::Kind::kAsk) {
      Ask();
      return;
    }
    if (row.kind == Row::Kind::kCommand) {
      if (!user_text_.starts_with(u"@")) {
        const auto& title = commands_[row.index].title;
        std::erase(recent_, title);
        recent_.insert(recent_.begin(), title);
        if (recent_.size() > kMaxResults) {
          recent_.pop_back();
        }
      }
      base::RepeatingClosure run = commands_[row.index].run;
      Hide();
      run.Run();
      return;
    }
    const AutocompleteMatch match = matches_[row.index];
    if (!match.destination_url.is_valid()) {
      return;
    }
    const GURL internal_url = InternalAddress(user_text_);
    // Teach Chromium where this text led, as its address bar does, so the
    // shortcuts provider completes it next time.
    if (!idle_ && !LocalQuery() && !internal_url.is_valid() && !user_text_.empty()) {
      if (scoped_refptr<ShortcutsBackend> shortcuts =
              ShortcutsBackendFactory::GetForProfile(profile_)) {
        shortcuts->AddOrUpdateShortcut(user_text_, match);
      }
    }
    // The root settings address opens Mori's native tab. Subpages and other
    // internal addresses retain Chromium's full WebUI (permissions, etc.).
    if (internal_url.is_valid() && internal_url.host() == "settings" &&
        internal_url.path() == "/" && !internal_url.has_query() &&
        !internal_url.has_ref()) {
      BrowserWindowInterface* browser = browser_view_->browser();
      Hide();
      if (ShowSettings(browser)) {
        return;
      }
    }
    Load(match, SwitchesToTab(row), disposition);
  }

  void Load(const AutocompleteMatch& match,
            bool switch_to_tab,
            std::optional<WindowOpenDisposition> disposition) {
    BrowserWindowInterface* browser = browser_view_->browser();
    Hide();
    NavigateParams params(browser, match.destination_url, match.transition);
    const bool little = IsLittleWindow(browser);
    if (disposition && !little) {
      params.disposition = *disposition;
    } else if (switch_to_tab && !little) {
      params.disposition = WindowOpenDisposition::kSwitchToTab;
    } else if (mode_ == CommandBarMode::kNewTab) {
      params.disposition = WindowOpenDisposition::kNewForegroundTab;
    } else {
      params.disposition = WindowOpenDisposition::kCurrentTab;
    }
    if (params.disposition == WindowOpenDisposition::kNewForegroundTab) {
      // New tabs go to the top of the tabs, under the favorites.
      params.tabstrip_index = IndexForNewTab(browser);
    }
    params.window_action = NavigateParams::WindowAction::kShowWindow;
    Navigate(&params);
  }

  // Shift+Delete removes the highlighted page from history.
  bool DeleteSelected() {
    if (selected_ < 0 || selected_ >= VisibleMatches()) {
      return false;
    }
    const Row row = rows_data_[selected_];
    if (row.kind != Row::Kind::kMatch) {
      return false;
    }
    const AutocompleteMatch match = matches_[row.index];
    if (!idle_) {
      if (!match.SupportsDeletion()) {
        return false;
      }
      controller_->DeleteMatch(match);
      return true;
    }
    if (match.type != omnibox::AutocompleteMatchType::kHistoryUrl) {
      return false;
    }
    if (history::HistoryService* history = HistoryServiceFactory::GetForProfile(
            profile_, ServiceAccessType::EXPLICIT_ACCESS)) {
      history->DeleteURLs({match.destination_url});
    }
    matches_.erase(matches_.begin() + row.index);
    rows_data_.clear();
    for (size_t i = 0; i < matches_.size(); ++i) {
      rows_data_.push_back({Row::Kind::kMatch, i});
    }
    selected_ = std::min(selected_, VisibleMatches() - 1);
    UpdateResults();
    UpdateBounds();
    return true;
  }

  void Ask() {
    const std::string prompt =
        base::UTF16ToUTF8(base::TrimWhitespace(TypedText(), base::TRIM_ALL));
    BrowserWindowInterface* browser = browser_view_->browser();
    Hide();
    if (!prompt.empty()) {
      AskAssistant(browser, prompt);
    }
  }

  void OnFieldBlurred() {
    // Hiding during a focus change re-enters the focus manager; do it after.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&CommandBar::HideIfUnfocused,
                                  weak_factory_.GetWeakPtr()));
  }

  // Closes the bar when focus moved elsewhere in the window, e.g. into the
  // page. When the window itself loses focus nothing is focused, and the bar
  // stays: the focus manager gives the field its focus back on return.
  void HideIfUnfocused() {
    views::FocusManager* focus_manager = GetFocusManager();
    if (focus_manager && focus_manager->GetFocusedView() &&
        !field_->HasFocus()) {
      Hide();
    }
  }

  // As Mori: 63% of the window's width (560 to 910px), centred, its top
  // 31.6% down the window (at most 296px).
  void UpdateBounds() {
    if (!GetWidget()) {
      return;
    }
    const gfx::Rect area = browser_view_->GetLocalBounds();
    const int width = std::min(
        std::clamp(static_cast<int>(area.width() * 0.63), 560, 910),
        area.width() - 32);
    const int panel_height = GetPreferredSize().height() - kShadowInsets.height();
    const int top = std::clamp(static_cast<int>(area.height() * 0.316), 16,
        std::max(16, std::min(296, area.height() - panel_height - 16)));
    gfx::Rect bounds(area.x() + (area.width() - width) / 2 -
                         kShadowInsets.left(),
                     area.y() + top - kShadowInsets.top(),
                     width + kShadowInsets.width(),
                     GetPreferredSize().height());
    PlaceChildWidget(browser_view_, GetWidget(), bounds);
  }

  raw_ptr<BrowserView> browser_view_;
  raw_ptr<Profile> profile_;
  CommandBarMode mode_ = CommandBarMode::kNewTab;
  FaviconCache favicon_cache_;
  std::unique_ptr<AutocompleteController> controller_;
  raw_ptr<views::ImageView> search_icon_ = nullptr;
  raw_ptr<CommandField> field_ = nullptr;
  raw_ptr<views::View> hairline_ = nullptr;
  raw_ptr<views::View> results_ = nullptr;
  raw_ptr<views::View> ask_hint_ = nullptr;
  raw_ptr<views::Label> tab_key_ = nullptr;
  raw_ptr<views::Label> ask_label_ = nullptr;
  std::u16string engine_name_;
  std::vector<raw_ptr<ResultRow>> rows_;
  std::vector<Row> rows_data_;
  std::vector<AutocompleteMatch> matches_;
  // Whether matches_[0] is Chromium's default match.
  bool has_default_ = false;
  std::vector<CommandItem> commands_;
  std::vector<std::u16string> recent_;
  // What the user typed; the field may also show `inline_text_` after it,
  // selected.
  std::u16string user_text_;
  std::u16string inline_text_;
  // Whether the last edit may be completed inline.
  bool allow_inline_ = false;
  // The field before the current edit, to tell typing from deleting.
  std::u16string before_text_;
  gfx::Range before_selection_;
  bool input_is_url_ = false;
  // Nothing typed since the bar opened (or the field was cleared).
  bool idle_ = false;
  base::CancelableTaskTracker history_tracker_;
  int selected_ = 0;
  base::ScopedObservation<AutocompleteController,
                          AutocompleteController::Observer>
      controller_observation_{this};
  base::ScopedObservation<views::View, views::ViewObserver>
      browser_view_observation_{this};
  base::WeakPtrFactory<CommandBar> weak_factory_{this};
};

BEGIN_METADATA(CommandBar)
END_METADATA

// Owns the command bar's widget. Stored on the BrowserView, so it goes away
// with the window.
class CommandBarHost : public views::WidgetObserver {
 public:
  explicit CommandBarHost(BrowserView* browser_view) {
    views::Widget* parent = browser_view->GetWidget();
    widget_ = std::make_unique<ThemeCopyingWidget>(parent);
    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_CONTROL);
    params.name = "MoriCommandBar";
    params.parent = parent->GetNativeView();
    params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    // Like the find bar: the browser window stays active and its focus
    // manager routes keys to the bar. An activatable child takes activation
    // from the window, which clears focus and closes the bar at once.
    params.activatable = views::Widget::InitParams::Activatable::kNo;
    widget_->Init(std::move(params));
    bar_ = widget_->SetContentsView(std::make_unique<CommandBar>(browser_view));
    widget_observation_.Observe(widget_.get());
  }

  ~CommandBarHost() override = default;

  CommandBar* bar() { return bar_; }

  // views::WidgetObserver:
  void OnWidgetDestroying(views::Widget* widget) override {
    bar_ = nullptr;
    widget_observation_.Reset();
  }

 private:
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<CommandBar> bar_ = nullptr;
  base::ScopedObservation<views::Widget, views::WidgetObserver>
      widget_observation_{this};
};

}  // namespace
}  // namespace mori

DEFINE_UI_CLASS_PROPERTY_TYPE(mori::CommandBarHost*)

namespace mori {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CommandBarHost, kCommandBarHostKey)
}  // namespace

bool ShowCommandBar(BrowserWindowInterface* browser, CommandBarMode mode) {
  if (!browser || (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL &&
                   !IsLittleWindow(browser))) {
    return false;
  }
  BrowserView* browser_view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!browser_view || !browser_view->GetWidget()) {
    return false;
  }
  CommandBarHost* host = browser_view->GetProperty(kCommandBarHostKey);
  if (!host || !host->bar()) {
    host = browser_view->SetProperty(
        kCommandBarHostKey, std::make_unique<CommandBarHost>(browser_view));
  }
  if (!host->bar()) {
    return false;
  }
  host->bar()->Show(IsLittleWindow(browser) ? CommandBarMode::kCurrentTab : mode);
  return true;
}

bool OpensCommandBarFromAddressField(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL;
}

}  // namespace mori
