// Sizes for Mori's window layout, shared by the patched Chromium layout code.

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_LAYOUT_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_LAYOUT_H_

namespace views {
class View;
}

namespace mori {

enum class PageStyle { kAdaptive, kMinimal, kRounded };
PageStyle GetPageStyle(const views::View* browser_view);
void SetPageStyle(views::View* browser_view, PageStyle style);
int PageMargin(const views::View* browser_view);
float PageRadius(const views::View* browser_view);

// With tabs in the sidebar the page is a card: inset from the window's right
// and bottom edges and rounded, like Zen Browser.
inline constexpr int kContentCardMargin = 8;
inline constexpr float kContentCardRadius = 10.0f;

// Reclaim space in narrow windows, including side-by-side desktop tiles.
constexpr int ContentMargin(int width) {
  return width < 640 ? 0 : width < 960 ? 4 : kContentCardMargin;
}

constexpr float ContentRadius(int width) {
  return width < 640 ? 0.f : width < 960 ? 6.f : kContentCardRadius;
}

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_LAYOUT_H_
