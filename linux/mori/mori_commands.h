// Actions offered by name in the command bar (Arc and Mori's commands):
// typing "settings", "new space" or "move tab" lists them.

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_COMMANDS_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_COMMANDS_H_

#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"

class BrowserWindowInterface;

namespace gfx {
struct VectorIcon;
}

namespace mori {

// How a command answered the query, best first.
enum class CommandMatch {
  // The query is the command's whole title, or one of its exact phrases.
  kExact,
  // Every word of the query starts a word of the title.
  kTitle,
  // Some query word only starts one of the command's keywords.
  kKeyword,
};

struct CommandItem {
  std::u16string title;
  const gfx::VectorIcon* icon = nullptr;
  // Its keyboard shortcut, shown at the end of the row ("Ctrl+S").
  std::u16string shortcut;
  base::RepeatingClosure run;
  CommandMatch match = CommandMatch::kKeyword;
};

// Each query word must appear in order, with gaps allowed between letters.
bool FuzzyMatch(std::u16string_view text, std::u16string_view query);

// Commands matching the query, best first. An explicit > allows fuzzy matches.
std::vector<CommandItem> MatchCommands(BrowserWindowInterface* browser,
                                       std::u16string_view query,
                                       size_t limit);

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_COMMANDS_H_
