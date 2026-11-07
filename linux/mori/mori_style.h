// Mori's shared look for its own panels (command bar, assistant, library,
// settings, cheatsheet, popovers): text and accent colours for the current
// theme, and the corner radii every surface picks from.
//
// The colours match Mori's palette in mori_color_mixer.cc.

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_STYLE_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_STYLE_H_

#include "third_party/skia/include/core/SkColor.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/color_utils.h"
#include "ui/views/view.h"

namespace mori {

// Mori's primary (oklch 0.62 0.13 241.5 light / 0.645 0.11 241 dark).
inline constexpr SkColor kPrimaryLight = SkColorSetRGB(0x29, 0x8E, 0xCD);
inline constexpr SkColor kPrimaryDark = SkColorSetRGB(0x48, 0x95, 0xCA);

// Corner radii, smallest to largest.
// Key caps, chips and small badges.
inline constexpr float kRadiusChip = 4;
// Buttons, segmented controls, menu items (Zen's toolbar buttons).
inline constexpr float kRadiusControl = 6;
// Sidebar rows, list rows and tiles.
inline constexpr float kRadiusRow = 8;
// Menus, popovers, the tab switcher and the library.
inline constexpr float kRadiusPopover = 12;
// The command bar, Zen's floating URL bar.
inline constexpr float kRadiusLauncher = 15;

// Whether `view` is drawn in Mori's dark theme.
inline bool IsDark(const views::View* view) {
  return view->GetColorProvider() &&
         color_utils::IsDark(
             view->GetColorProvider()->GetColor(ui::kColorFrameActive));
}

// Text and icons.
inline SkColor Foreground(const views::View* view, SkAlpha alpha = 0xFF) {
  return SkColorSetA(IsDark(view) ? SkColorSetRGB(0xEE, 0xEE, 0xEF)
                                  : SkColorSetRGB(0x1D, 0x1F, 0x22),
                     alpha);
}

// Secondary text.
inline SkColor Muted(const views::View* view) {
  return IsDark(view) ? SkColorSetRGB(0xA0, 0xA1, 0xA2)
                      : SkColorSetRGB(0x5A, 0x5C, 0x5E);
}

// Selection, links, switches and primary buttons.
inline SkColor Primary(const views::View* view) {
  return IsDark(view) ? kPrimaryDark : kPrimaryLight;
}

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_STYLE_H_
