// What Mori Sync syncs: bookmarks, boosts, the theme and Mori's settings.

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/views/mori/mori_boosts.h"
#include "chrome/browser/ui/views/mori/mori_little.h"
#include "chrome/browser/ui/views/mori/mori_sync.h"
#include "chrome/browser/ui/views/mori/mori_sync_core.h"
#include "chrome/browser/ui/views/mori/mori_themes.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/base_bookmark_model_observer.h"
#include "components/bookmarks/browser/bookmark_model_observer.h"
#include "components/bookmarks/browser/bookmark_node.h"
#include "components/bookmarks/common/bookmark_metrics.h"
#include "url/gurl.h"

namespace mori {
namespace {

// ---- Boosts, by site.

class BoostsSource : public SyncSource {
 public:
  explicit BoostsSource(Profile* profile) : profile_(profile) {}
  const char* collection() const override { return "boosts"; }
  void WhenReady(base::OnceClosure ready) override {
    WhenBoostsLoaded(profile_, std::move(ready));
  }
  std::map<std::string, base::Value> Items() override {
    return GetBoostsForSync(profile_);
  }
  void Apply(const Changes& changes, bool first_sync) override {
    ApplySyncedBoosts(profile_, changes);
  }
  base::CallbackListSubscription AddChangedCallback(
      base::RepeatingClosure changed) override {
    return AddBoostsChangedCallback(profile_, std::move(changed));
  }

 private:
  raw_ptr<Profile> profile_;
};

// ---- The theme: one item, {"colors": ["#RRGGBB", "#RRGGBB"]} or {}.

std::string Hex(SkColor color) {
  return base::StringPrintf("#%02X%02X%02X", SkColorGetR(color),
                            SkColorGetG(color), SkColorGetB(color));
}

std::optional<SkColor> FromHex(const base::Value& value) {
  uint32_t rgb = 0;
  if (!value.is_string() || value.GetString().size() != 7 ||
      value.GetString()[0] != '#' ||
      !base::HexStringToUInt(std::string_view(value.GetString()).substr(1),
                             &rgb)) {
    return std::nullopt;
  }
  return SkColorSetRGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

class ThemeSource : public SyncSource {
 public:
  explicit ThemeSource(Profile* profile) : profile_(profile) {}
  const char* collection() const override { return "theme"; }
  void WhenReady(base::OnceClosure ready) override {
    WhenThemeLoaded(profile_, std::move(ready));
  }
  std::map<std::string, base::Value> Items() override {
    base::DictValue theme;
    if (ThemeColors colors = GetProfileTheme(profile_)) {
      theme.Set("colors", base::ListValue()
                              .Append(Hex(colors->first))
                              .Append(Hex(colors->second)));
    }
    std::map<std::string, base::Value> items;
    items.emplace("theme", std::move(theme));
    return items;
  }
  void Apply(const Changes& changes, bool first_sync) override {
    auto it = changes.find("theme");
    if (it == changes.end() || !it->second || !it->second->is_dict()) {
      return;
    }
    ThemeColors colors;
    const base::ListValue* list = it->second->GetDict().FindList("colors");
    if (list && list->size() == 2) {
      std::optional<SkColor> a = FromHex((*list)[0]);
      std::optional<SkColor> b = FromHex((*list)[1]);
      if (a && b) {
        colors = std::make_pair(*a, *b);
      }
    }
    if (colors != GetProfileTheme(profile_)) {
      SetProfileTheme(profile_, colors);
    }
  }
  base::CallbackListSubscription AddChangedCallback(
      base::RepeatingClosure changed) override {
    return AddProfileThemeObserver(profile_, std::move(changed));
  }

 private:
  raw_ptr<Profile> profile_;
};

// ---- Mori's settings, one item each.

constexpr char kLinks[] = "external_links";
constexpr char kArchive[] = "archive_after_hours";

class SettingsSource : public SyncSource {
 public:
  explicit SettingsSource(Profile* profile) : profile_(profile) {}
  const char* collection() const override { return "settings"; }
  void WhenReady(base::OnceClosure ready) override {
    WhenMoriSettingsLoaded(profile_, std::move(ready));
  }
  std::map<std::string, base::Value> Items() override {
    std::map<std::string, base::Value> items;
    items.emplace(kLinks, LinksOpenInLittle(profile_) ? "little_window"
                                                      : "current_space");
    items.emplace(kArchive, ArchiveAfterHours(profile_));
    return items;
  }
  void Apply(const Changes& changes, bool first_sync) override {
    for (const auto& [name, value] : changes) {
      if (!value) {
        continue;
      }
      if (name == kLinks && value->is_string()) {
        const bool little = value->GetString() != "current_space";
        if (little != LinksOpenInLittle(profile_)) {
          SetLinksOpenInLittle(profile_, little);
        }
      } else if (name == kArchive && value->is_int() && value->GetInt() >= 0 &&
                 value->GetInt() != ArchiveAfterHours(profile_)) {
        SetArchiveAfterHours(profile_, value->GetInt());
      }
    }
  }
  base::CallbackListSubscription AddChangedCallback(
      base::RepeatingClosure changed) override {
    return AddMoriSettingsCallback(profile_, std::move(changed));
  }

 private:
  raw_ptr<Profile> profile_;
};

// ---- Bookmarks, by UUID: {parent, prev, title, url | folder}. "parent"
// and "prev" (the sibling before, "" for the first) are UUIDs; the bookmark
// bar, Other Bookmarks and Mobile Bookmarks have the same UUIDs everywhere.

using bookmarks::BookmarkModel;
using bookmarks::BookmarkNode;

constexpr auto kEdit = bookmarks::metrics::BookmarkEditSource::kOther;

class BookmarksSource : public SyncSource,
                        public bookmarks::BaseBookmarkModelObserver {
 public:
  explicit BookmarksSource(Profile* profile)
      : model_(BookmarkModelFactory::GetForBrowserContext(profile)) {
    if (model_) {
      observation_.Observe(model_);
    }
  }

  const char* collection() const override { return "bookmarks"; }

  void WhenReady(base::OnceClosure ready) override {
    if (!model_ || model_->loaded()) {
      std::move(ready).Run();
    } else {
      when_loaded_.push_back(std::move(ready));
    }
  }

  std::map<std::string, base::Value> Items() override {
    std::map<std::string, base::Value> items;
    if (!model_ || !model_->loaded()) {
      return items;
    }
    for (const BookmarkNode* root : Roots()) {
      AddItems(root, items);
    }
    return items;
  }

  void Apply(const Changes& changes, bool first_sync) override {
    if (!model_ || !model_->loaded()) {
      return;
    }
    applying_ = true;
    model_->BeginExtensiveChanges();
    // Folders whose children need putting in order, by UUID: a node can
    // go away during the batch.
    std::set<std::string> touched;
    // Places and edits first, so that a node moved out of a deleted folder
    // is out before the folder goes.
    std::map<std::string, const base::DictValue*> pending;
    for (const auto& [uuid, value] : changes) {
      if (value && value->is_dict()) {
        pending[uuid] = &value->GetDict();
      }
    }
    // Parents before children: place what has a parent, until nothing does.
    bool progress = true;
    while (!pending.empty() && progress) {
      progress = false;
      for (auto it = pending.begin(); it != pending.end();) {
        const std::string* parent_id = it->second->FindString("parent");
        const BookmarkNode* parent =
            parent_id ? Find(*parent_id) : model_->other_node();
        if (!parent || !parent->is_folder()) {
          ++it;
          continue;
        }
        Place(it->first, *it->second, parent, changes, first_sync, touched);
        it = pending.erase(it);
        progress = true;
      }
    }
    // A parent that no longer exists: keep the bookmark in Other Bookmarks.
    for (const auto& [uuid, dict] : pending) {
      Place(uuid, *dict, model_->other_node(), changes, first_sync, touched);
    }
    for (const auto& [uuid, value] : changes) {
      if (!value) {
        Delete(uuid, changes, touched);
      }
    }
    for (const std::string& uuid : touched) {
      if (const BookmarkNode* parent = Find(uuid);
          parent && parent->is_folder()) {
        Reorder(parent, changes);
      }
    }
    model_->EndExtensiveChanges();
    applying_ = false;
    changed_.Notify();
  }

  base::CallbackListSubscription AddChangedCallback(
      base::RepeatingClosure changed) override {
    return changed_.Add(std::move(changed));
  }

  // bookmarks::BaseBookmarkModelObserver:
  void BookmarkModelChanged() override {
    if (!applying_) {
      changed_.Notify();
    }
  }
  void BookmarkModelLoaded(bool ids_reassigned) override {
    std::vector<base::OnceClosure> waiting;
    waiting.swap(when_loaded_);
    for (base::OnceClosure& closure : waiting) {
      std::move(closure).Run();
    }
  }
  void BookmarkModelBeingDeleted() override {
    observation_.Reset();
    model_ = nullptr;
  }

 private:
  std::vector<const BookmarkNode*> Roots() const {
    return {model_->bookmark_bar_node(), model_->other_node(),
            model_->mobile_node()};
  }

  bool Contains(const BookmarkNode* node) const {
    for (const BookmarkNode* root : Roots()) {
      if (node == root || node->HasAncestor(root)) {
        return true;
      }
    }
    return false;
  }

  const BookmarkNode* Find(const std::string& uuid) const {
    for (const BookmarkNode* root : Roots()) {
      if (root && root->uuid().AsLowercaseString() == uuid) {
        return root;
      }
    }
    const base::Uuid parsed = base::Uuid::ParseLowercase(uuid);
    if (!parsed.is_valid()) {
      return nullptr;
    }
    const BookmarkNode* node = model_->GetNodeByUuid(
        parsed, BookmarkModel::NodeTypeForUuidLookup::kLocalOrSyncableNodes);
    return node && Contains(node) ? node : nullptr;
  }

  static std::string UuidOf(const BookmarkNode* node) {
    return node->uuid().AsLowercaseString();
  }

  static void AddItems(const BookmarkNode* folder,
                       std::map<std::string, base::Value>& items) {
    std::string prev;
    for (const auto& child : folder->children()) {
      const std::string uuid = child->uuid().AsLowercaseString();
      base::DictValue item;
      item.Set("parent", folder->uuid().AsLowercaseString());
      item.Set("prev", prev);
      item.Set("title", base::UTF16ToUTF8(child->GetTitle()));
      if (child->is_url()) {
        item.Set("url", child->url().spec());
      } else {
        item.Set("folder", true);
        AddItems(child.get(), items);
      }
      items.emplace(uuid, std::move(item));
      prev = uuid;
    }
  }

  // Creates or updates the node `uuid` under `parent`, at its end for now
  // (Reorder puts it in place).
  void Place(const std::string& uuid,
             const base::DictValue& dict,
             const BookmarkNode* parent,
             const Changes& changes,
             bool first_sync,
             std::set<std::string>& touched) {
    const std::string* title = dict.FindString("title");
    const std::u16string title16 =
        title ? base::UTF8ToUTF16(*title) : std::u16string();
    const std::string* url_text = dict.FindString("url");
    const bool folder = dict.FindBool("folder").value_or(false);
    const GURL url = url_text ? GURL(*url_text) : GURL();
    if (!folder && !url.is_valid()) {
      return;
    }
    touched.insert(UuidOf(parent));
    if (const BookmarkNode* node = Find(uuid)) {
      if (model_->is_permanent_node(node)) {
        return;
      }
      if (node->GetTitle() != title16) {
        model_->SetTitle(node, title16, kEdit);
      }
      if (node->is_url() && !folder && node->url() != url) {
        model_->SetURL(node, url, kEdit);
      }
      if (node->parent() != parent && !parent->HasAncestor(node)) {
        touched.insert(UuidOf(node->parent()));
        model_->Move(node, parent, parent->children().size());
      }
      return;
    }
    const base::Uuid parsed = base::Uuid::ParseLowercase(uuid);
    if (!parsed.is_valid()) {
      return;
    }
    // A device's first sync: a bookmark it already has under the same
    // parent (both devices imported the same ones) becomes the synced one
    // rather than a duplicate.
    const BookmarkNode* twin =
        first_sync ? FindTwin(parent, title16, folder, url, changes) : nullptr;
    const BookmarkNode* node =
        folder ? model_->AddFolder(parent, parent->children().size(), title16,
                                   nullptr, std::nullopt, parsed)
               : model_->AddURL(parent, parent->children().size(), title16,
                                url, nullptr, std::nullopt, parsed);
    if (twin && node) {
      while (!twin->children().empty()) {
        model_->Move(twin->children().front().get(), node,
                     node->children().size());
      }
      model_->Remove(twin, kEdit, FROM_HERE);
    }
  }

  const BookmarkNode* FindTwin(const BookmarkNode* parent,
                               const std::u16string& title,
                               bool folder,
                               const GURL& url,
                               const Changes& changes) const {
    for (const auto& child : parent->children()) {
      if (child->is_folder() == folder && child->GetTitle() == title &&
          (folder || child->url() == url) &&
          !changes.contains(child->uuid().AsLowercaseString())) {
        return child.get();
      }
    }
    return nullptr;
  }

  void Delete(const std::string& uuid,
              const Changes& changes,
              std::set<std::string>& touched) {
    const BookmarkNode* node = Find(uuid);
    if (!node || model_->is_permanent_node(node)) {
      return;
    }
    // What the other device didn't know was in the folder survives it.
    if (node->is_folder()) {
      std::vector<const BookmarkNode*> keep;
      for (const auto& child : node->children()) {
        auto change = changes.find(child->uuid().AsLowercaseString());
        if (change == changes.end() || change->second) {
          keep.push_back(child.get());
        }
      }
      for (const BookmarkNode* child : keep) {
        model_->Move(child, node->parent(), node->parent()->children().size());
      }
    }
    touched.insert(UuidOf(node->parent()));
    model_->Remove(node, kEdit, FROM_HERE);
  }

  // Puts `parent`'s children in the order their "prev" names give: synced
  // ones from the change, the others where they are.
  void Reorder(const BookmarkNode* parent, const Changes& changes) {
    std::vector<std::pair<std::string, std::string>> id_and_prev;
    std::map<std::string, const BookmarkNode*> nodes;
    std::string prev;
    for (const auto& child : parent->children()) {
      const std::string uuid = child->uuid().AsLowercaseString();
      nodes[uuid] = child.get();
      std::string wanted = prev;
      auto change = changes.find(uuid);
      if (change != changes.end() && change->second &&
          change->second->is_dict()) {
        if (const std::string* p = change->second->GetDict().FindString(
                "prev")) {
          wanted = *p;
        }
      }
      id_and_prev.emplace_back(uuid, wanted);
      prev = uuid;
    }
    std::vector<const BookmarkNode*> ordered;
    for (const std::string& uuid : sync::OrderSiblings(id_and_prev)) {
      ordered.push_back(nodes[uuid]);
    }
    bool same = true;
    for (size_t i = 0; i < ordered.size(); ++i) {
      same = same && parent->children()[i].get() == ordered[i];
    }
    if (!same) {
      model_->ReorderChildren(parent, ordered);
    }
  }

  raw_ptr<BookmarkModel> model_;
  base::ScopedObservation<BookmarkModel, bookmarks::BookmarkModelObserver>
      observation_{this};
  std::vector<base::OnceClosure> when_loaded_;
  base::RepeatingClosureList changed_;
  bool applying_ = false;
};

}  // namespace

std::vector<std::unique_ptr<SyncSource>> CreateSyncSources(Profile* profile) {
  std::vector<std::unique_ptr<SyncSource>> sources;
  sources.push_back(std::make_unique<BookmarksSource>(profile));
  sources.push_back(std::make_unique<BoostsSource>(profile));
  sources.push_back(std::make_unique<ThemeSource>(profile));
  sources.push_back(std::make_unique<SettingsSource>(profile));
  return sources;
}

}  // namespace mori
