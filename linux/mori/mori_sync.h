// Mori Sync: keeps a profile's bookmarks, boosts, theme and Mori settings
// the same on your devices, through your own server on your tailnet
// (sync/server). Everything is encrypted with a sync key that never leaves
// your devices; the server stores only ciphertext. See docs/SYNC.md.

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_H_

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/time/time.h"
#include "base/values.h"

class Profile;

namespace mori {

// One kind of synced data. Items are keyed by a stable id of their own (a
// site, a bookmark's UUID) and are JSON values.
class SyncSource {
 public:
  using Changes = std::map<std::string, std::optional<base::Value>>;

  virtual ~SyncSource() = default;
  // The collection name the server sees, e.g. "boosts".
  virtual const char* collection() const = 0;
  // Runs `ready` once the data is loaded.
  virtual void WhenReady(base::OnceClosure ready) = 0;
  virtual std::map<std::string, base::Value> Items() = 0;
  // Remote edits: a value to set, or nothing to delete. `first_sync` is set
  // on this device's first sync, when it should merge with what it has.
  virtual void Apply(const Changes& changes, bool first_sync) = 0;
  virtual base::CallbackListSubscription AddChangedCallback(
      base::RepeatingClosure changed) = 0;
};

// Made by mori_sync_sources.cc.
std::vector<std::unique_ptr<SyncSource>> CreateSyncSources(Profile* profile);

// Starts syncing `profile` if it is set up (called as its windows open).
void StartSync(Profile* profile);

struct SyncStatus {
  enum class State { kOff, kStarting, kSyncing, kSynced, kError };
  State state = State::kOff;
  std::string server;
  // Why it's in kError, for people.
  std::u16string error;
  base::Time last_synced;
};

SyncStatus GetSyncStatus(Profile* profile);
base::CallbackListSubscription AddSyncStatusCallback(
    Profile* profile,
    base::RepeatingClosure changed);

// `done` gets nothing on success, or a message for people.
using SyncDone = base::OnceCallback<void(std::optional<std::u16string>)>;

// Claims a new server with the setup code it printed, under a new sync key.
void SetUpSync(Profile* profile,
               const std::string& server,
               const std::string& setup_code,
               SyncDone done);

// Joins a server another device set up, with its sync key.
void JoinSync(Profile* profile,
              const std::string& server,
              const std::string& sync_key,
              SyncDone done);

// Stops syncing and forgets the key on this device. Data stays as it is,
// here and on the server.
void TurnOffSync(Profile* profile);

// The sync key, to add another device; empty when sync is off.
std::string GetSyncKey(Profile* profile);

void SyncNow(Profile* profile);

}  // namespace mori

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_H_
