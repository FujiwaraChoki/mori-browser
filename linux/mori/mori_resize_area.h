// Preserve Chromium's dragging and keyboard resizing. Double-clicking the
// divider uses the same resize delegate so snapping and persistence agree.
#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_RESIZE_AREA_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_RESIZE_AREA_H_

#include "base/memory/raw_ptr.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/events/event.h"
#include "ui/views/controls/resize_area.h"
#include "ui/views/controls/resize_area_delegate.h"

namespace mori {

class SidebarResizeArea final : public views::ResizeArea {
  METADATA_HEADER(SidebarResizeArea, views::ResizeArea)

 public:
  SidebarResizeArea(views::ResizeAreaDelegate* delegate, int default_width)
      : ResizeArea(delegate),
        delegate_(delegate),
        default_width_(default_width) {}

  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton() && event.GetClickCount() == 2) {
      delegate_->OnResize(default_width_ - parent()->width(), true);
      return true;
    }
    return ResizeArea::OnMousePressed(event);
  }

 private:
  const raw_ptr<views::ResizeAreaDelegate> delegate_;
  const int default_width_;
};

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_RESIZE_AREA_H_
