// Mori's theme (Arc's and Mori's gradient themes): a two-colour gradient
// that washes over the window's chrome. One per profile, chosen in
// Settings, kept in "Mori Theme.json".

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_THEMES_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_THEMES_H_

#include <array>
#include <optional>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "third_party/skia/include/core/SkColor.h"

class BrowserView;
class BrowserWindowInterface;
class Profile;

namespace gfx {
class Canvas;
}  // namespace gfx

namespace views {
class View;
}

namespace mori {

// The theme's gradient; none is the plain chrome.
using ThemeColors = std::optional<std::pair<SkColor, SkColor>>;

struct ThemePreset {
  const char16_t* name;
  SkColor base;
  SkColor accent;
};

inline constexpr ThemePreset kThemePresets[] = {
    {u"Forest", 0xFF17221D, 0xFF94C5A5},
    {u"Mist", 0xFFEEF1EF, 0xFF477563},
    {u"Midnight", 0xFF111318, 0xFF94AAEF},
    {u"Graphite", 0xFF202124, 0xFFD0D3D8},
    {u"Sakura", 0xFFF6EEF1, 0xFFB66B87},
    {u"Sand", 0xFFF3EEE5, 0xFF98734E},
    {u"Matcha", 0xFFE8EDDF, 0xFF668557},
    {u"OLED", 0xFF000000, 0xFFACB8CA},
};

// Mori's colour pairs (workspace.rs NEW_SPACE_COLORS).
inline constexpr std::array<std::pair<SkColor, SkColor>, 8> kThemeGradients = {{
    {SkColorSetRGB(0x6E, 0x5B, 0xD8), SkColorSetRGB(0x9B, 0x5B, 0xD8)},
    {SkColorSetRGB(0x35, 0x77, 0xD4), SkColorSetRGB(0x5B, 0x5B, 0xD8)},
    {SkColorSetRGB(0x1F, 0x94, 0x88), SkColorSetRGB(0x2F, 0x78, 0xA8)},
    {SkColorSetRGB(0xD9, 0x70, 0x2E), SkColorSetRGB(0xC9, 0x4E, 0x5A)},
    {SkColorSetRGB(0xD2, 0x4E, 0x7C), SkColorSetRGB(0x9C, 0x4E, 0xD2)},
    {SkColorSetRGB(0x4F, 0x9A, 0x3C), SkColorSetRGB(0x2C, 0x8C, 0x78)},
    {SkColorSetRGB(0xC4, 0x8A, 0x1E), SkColorSetRGB(0xC4, 0x5A, 0x1E)},
    {SkColorSetRGB(0x8E, 0x5B, 0xD0), SkColorSetRGB(0xC8, 0x5B, 0xA8)},
}};

// Copyable color pairs for theme sharing, e.g. "#17221D #94C5A5".
std::u16string ThemeCode(ThemeColors colors);
ThemeColors ParseThemeCode(const std::u16string& text);
bool HasNamedSpace(BrowserWindowInterface* browser);
ThemeColors GetTheme(BrowserWindowInterface* browser);
void SetTheme(BrowserWindowInterface* browser, ThemeColors colors);

// The same, by profile (for Mori Sync).
ThemeColors GetProfileTheme(Profile* profile);
void SetProfileTheme(Profile* profile, ThemeColors colors);
base::CallbackListSubscription AddProfileThemeObserver(
    Profile* profile,
    base::RepeatingClosure closure);
void WhenThemeLoaded(Profile* profile, base::OnceClosure loaded);

// Runs when the theme changes (or the saved theme is read).
base::CallbackListSubscription AddThemeObserver(BrowserWindowInterface* browser,
                                                base::RepeatingClosure closure);

// Paints the theme's wash over a frame or toolbar background that `view`
// just painted (called from ThemedBackground).
void PaintThemeWash(gfx::Canvas* canvas,
                    const views::View* view,
                    const BrowserView* browser_view);

// Repaints the chrome of `browser`'s window, for a new theme.
void RepaintThemeWash(BrowserWindowInterface* browser);

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_THEMES_H_
