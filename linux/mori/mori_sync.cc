#include "chrome/browser/ui/views/mori/mori_sync.h"

#include <algorithm>
#include <set>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/views/mori/mori_json_file.h"
#include "chrome/browser/ui/views/mori/mori_sync_core.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "content/public/browser/storage_partition.h"
#include "net/base/net_errors.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

namespace mori {
namespace {

constexpr char kStateFile[] = "Mori Sync.json";
// Records per request, both ways.
constexpr int kBatch = 500;
// How long the server may hold a request open waiting for changes.
constexpr int kLongPollSeconds = 50;
// Local edits are sent this long after the last one.
constexpr base::TimeDelta kPushDelay = base::Seconds(1);
constexpr base::TimeDelta kFirstRetry = base::Seconds(5);
constexpr base::TimeDelta kMaxRetry = base::Minutes(5);
constexpr size_t kMaxResponse = 64 * 1024 * 1024;

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("mori_sync", R"(
      semantics {
        sender: "Mori Sync"
        description:
          "Keeps bookmarks, boosts, the theme and Mori settings the same on "
          "the user's devices, through a sync server the user runs on their "
          "own Tailscale network."
        trigger:
          "The user set up sync in Settings; then on start, after local "
          "changes, and while waiting for changes from other devices."
        data:
          "Records encrypted with the user's sync key (AES-256-GCM), opaque "
          "record ids and versions, and a token derived from the sync key."
        destination: OTHER
        destination_other: "The user's own mori-sync server on Tailscale."
      }
      policy {
        cookies_allowed: NO
        setting: "Settings > Sync > Turn Off Sync."
        policy_exception_justification: "Off unless the user sets it up."
      })");

const void* const kServiceKey = &kServiceKey;

std::u16string Unreachable(const GURL& server) {
  return u"Mori can't reach " + base::UTF8ToUTF16(server.host()) +
         u". Is Tailscale on here, and is mori-sync running?";
}

// A request's outcome: its HTTP status (0 when there was no answer) and
// body.
struct Response {
  int status = 0;
  std::string body;
  std::optional<base::DictValue> Json() const {
    return base::JSONReader::ReadDict(body, base::JSON_PARSE_RFC);
  }
};

using ResponseCallback = base::OnceCallback<void(Response)>;

std::unique_ptr<network::SimpleURLLoader> Send(
    Profile* profile,
    const GURL& url,
    const std::string& method,
    const std::string& token,
    std::optional<std::string> body,
    base::TimeDelta timeout,
    ResponseCallback callback) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = method;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  if (!token.empty()) {
    request->headers.SetHeader("Authorization", "Bearer " + token);
  }
  auto loader = network::SimpleURLLoader::Create(std::move(request),
                                                 kTrafficAnnotation);
  if (body) {
    loader->AttachStringForUpload(std::move(*body), "application/json");
  }
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(timeout);
  network::SimpleURLLoader* raw = loader.get();
  raw->DownloadToString(
      profile->GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess()
          .get(),
      base::BindOnce(
          [](network::SimpleURLLoader* loader, ResponseCallback callback,
             std::optional<std::string> body) {
            Response response;
            if (loader->ResponseInfo() && loader->ResponseInfo()->headers) {
              response.status =
                  loader->ResponseInfo()->headers->response_code();
            }
            response.body = body.value_or(std::string());
            std::move(callback).Run(std::move(response));
          },
          raw, std::move(callback)),
      kMaxResponse);
  return loader;
}

// What this device remembers of each synced item: its real id, the version
// it last sent or applied, and a hash of that value, to notice edits.
struct Item {
  std::string id;
  std::string version;
  std::string hash;
  bool deleted = false;
  // Edited here, not yet accepted by the server.
  bool dirty = false;
};

class SyncService : public base::SupportsUserData::Data,
                    public ProfileObserver {
 public:
  static SyncService* For(Profile* profile) {
    if (!profile) {
      return nullptr;
    }
    profile = profile->GetOriginalProfile();
    if (profile->IsGuestSession() || profile->IsSystemProfile()) {
      return nullptr;
    }
    auto* service =
        static_cast<SyncService*>(profile->GetUserData(kServiceKey));
    if (!service) {
      auto owned = std::make_unique<SyncService>(profile);
      service = owned.get();
      profile->SetUserData(kServiceKey, std::move(owned));
    }
    return service;
  }

  explicit SyncService(Profile* profile)
      : profile_(profile),
        file_(profile->GetPath().AppendASCII(kStateFile),
              base::BindOnce(&SyncService::OnStateLoaded,
                             base::Unretained(this))) {
    observation_.Observe(profile);
  }

  ~SyncService() override = default;

  const SyncStatus& status() const { return status_; }

  base::CallbackListSubscription AddStatusCallback(
      base::RepeatingClosure callback) {
    return status_callbacks_.Add(std::move(callback));
  }

  std::string FormattedKey() const {
    return key_ ? sync::FormatSyncKey(*key_) : std::string();
  }

  void SetUp(const std::string& server,
             const std::string& setup_code,
             SyncDone done) {
    std::optional<GURL> url = sync::ServerUrl(server);
    if (!url) {
      std::move(done).Run(NotTailnet());
      return;
    }
    const sync::SyncKey key = sync::NewSyncKey();
    const sync::Keys keys = sync::DeriveKeys(key);
    std::string body;
    base::JSONWriter::Write(
        base::Value(base::DictValue()
                        .Set("setup_code", setup_code)
                        .Set("token_sha256", sync::TokenHash(keys.token))),
        &body);
    setup_loader_ = Send(
        profile_, url->Resolve("v1/claim"), "POST", std::string(),
        std::move(body), base::Seconds(30),
        base::BindOnce(&SyncService::OnClaimed, weak_factory_.GetWeakPtr(),
                       *url, key, std::move(done)));
  }

  void Join(const std::string& server,
            const std::string& typed_key,
            SyncDone done) {
    std::optional<GURL> url = sync::ServerUrl(server);
    if (!url) {
      std::move(done).Run(NotTailnet());
      return;
    }
    std::optional<sync::SyncKey> key = sync::ParseSyncKey(typed_key);
    if (!key) {
      std::move(done).Run(
          u"That isn't a sync key. Copy it from Settings > Sync on a device "
          u"that syncs.");
      return;
    }
    setup_loader_ = Send(
        profile_, url->Resolve("v1/changes?since=0&limit=1"), "GET",
        sync::DeriveKeys(*key).token, std::nullopt, base::Seconds(30),
        base::BindOnce(&SyncService::OnJoinChecked,
                       weak_factory_.GetWeakPtr(), *url, *key,
                       std::move(done)));
  }

  void TurnOff() {
    Stop();
    key_.reset();
    server_ = GURL();
    cursor_ = 0;
    merged_ = false;
    items_.clear();
    clock_.reset();
    encrypted_key_.clear();
    file_.Write(base::Value(base::DictValue()));
    SetState(SyncStatus::State::kOff);
  }

  void SyncNow() {
    if (!running_) {
      return;
    }
    retry_timer_.Stop();
    poll_loader_.reset();
    Pull(/*wait=*/false);
  }

  // Starts once the state is read and the key decrypted.
  void Start() {
    start_requested_ = true;
    MaybeRun();
  }

 private:
  static std::u16string NotTailnet() {
    return u"Use your server's Tailscale name or address, like "
           u"myserver:8787 or 100.101.102.103:8787.";
  }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override {
    Stop();
    sources_.clear();
    source_subscriptions_.clear();
    setup_loader_.reset();
    observation_.Reset();
    shutting_down_ = true;
  }

  void Stop() {
    running_ = false;
    poll_loader_.reset();
    push_loader_.reset();
    push_timer_.Stop();
    retry_timer_.Stop();
    pushing_ = false;
  }

  // ---- State on disk.

  void OnStateLoaded(std::optional<base::Value> value) {
    if (!value || !value->is_dict()) {
      loaded_ = true;
      SetState(SyncStatus::State::kOff);
      return;
    }
    const base::DictValue& dict = value->GetDict();
    const std::string* server = dict.FindString("server");
    const std::string* device = dict.FindString("device");
    if (!server || !device) {
      loaded_ = true;
      SetState(SyncStatus::State::kOff);
      return;
    }
    server_ = GURL(*server);
    clock_ = std::make_unique<sync::Clock>(*device);
    if (const std::string* clock = dict.FindString("clock")) {
      clock_->Observe(*clock);
    }
    if (const std::string* cursor = dict.FindString("cursor")) {
      base::StringToInt64(*cursor, &cursor_);
    }
    merged_ = dict.FindBool("merged").value_or(false);
    if (const base::DictValue* collections = dict.FindDict("items")) {
      for (auto [collection, records] : *collections) {
        if (!records.is_dict()) {
          continue;
        }
        auto& items = items_[collection];
        for (auto [record_id, entry] : records.GetDict()) {
          const base::ListValue* list = entry.GetIfList();
          if (!list || list->size() != 4 || !(*list)[0].is_string() ||
              !(*list)[1].is_string() || !(*list)[2].is_string() ||
              !(*list)[3].is_int()) {
            continue;
          }
          const int flags = (*list)[3].GetInt();
          items[record_id] = {(*list)[0].GetString(), (*list)[1].GetString(),
                              (*list)[2].GetString(), (flags & 1) != 0,
                              (flags & 2) != 0};
        }
      }
    }
    SetState(SyncStatus::State::kStarting);
    // A key written by hand or a script ("sync_key") is taken in and
    // stored encrypted like any other.
    const std::string* plain_key = dict.FindString("sync_key");
    const std::string* encrypted = dict.FindString("key");
    if (plain_key) {
      if (std::optional<sync::SyncKey> key = sync::ParseSyncKey(*plain_key)) {
        // Written back, encrypted, once the keyring has done that.
        SetKey(*key);
        loaded_ = true;
        MaybeRun();
        return;
      }
    }
    std::string ciphertext;
    if (!encrypted || !base::Base64Decode(*encrypted, &ciphertext)) {
      loaded_ = true;
      Fail(u"Mori lost this device's sync key. Turn sync off, then join "
           u"again with the key from another device.");
      return;
    }
    g_browser_process->os_crypt_async()->GetInstance(base::BindOnce(
        &SyncService::OnKeyDecryptor, weak_factory_.GetWeakPtr(),
        std::move(ciphertext)));
  }

  void OnKeyDecryptor(std::string ciphertext,
                      scoped_refptr<os_crypt_async::Encryptor> encryptor) {
    loaded_ = true;
    encryptor_ = encryptor;
    std::string plain;
    std::optional<sync::SyncKey> key;
    if (encryptor && encryptor->DecryptString(ciphertext, &plain)) {
      key = sync::ParseSyncKey(plain);
    }
    if (!key) {
      Fail(u"Mori can't unlock this device's sync key (the system keyring "
           u"changed?). Turn sync off, then join again.");
      return;
    }
    key_ = key;
    keys_ = sync::DeriveKeys(*key);
    encrypted_key_ = ciphertext;
    MaybeRun();
  }

  void SetKey(const sync::SyncKey& key) {
    key_ = key;
    keys_ = sync::DeriveKeys(key);
    encrypted_key_.clear();
    // Saved once it is encrypted.
    g_browser_process->os_crypt_async()->GetInstance(base::BindOnce(
        [](base::WeakPtr<SyncService> self, sync::SyncKey key,
           scoped_refptr<os_crypt_async::Encryptor> encryptor) {
          std::string ciphertext;
          if (!self || !encryptor ||
              !encryptor->EncryptString(sync::FormatSyncKey(key),
                                        &ciphertext)) {
            return;
          }
          self->encryptor_ = encryptor;
          if (self->key_ == key) {
            self->encrypted_key_ = ciphertext;
            self->Save();
          }
        },
        weak_factory_.GetWeakPtr(), key));
  }

  void Save() {
    if (!clock_ || server_.is_empty()) {
      return;
    }
    base::DictValue collections;
    for (const auto& [collection, items] : items_) {
      base::DictValue records;
      for (const auto& [record_id, item] : items) {
        records.Set(record_id, base::ListValue()
                                   .Append(item.id)
                                   .Append(item.version)
                                   .Append(item.hash)
                                   .Append((item.deleted ? 1 : 0) |
                                           (item.dirty ? 2 : 0)));
      }
      collections.Set(collection, std::move(records));
    }
    base::DictValue dict;
    dict.Set("server", server_.spec());
    dict.Set("device", clock_->device());
    dict.Set("clock", clock_->Current());
    dict.Set("cursor", base::NumberToString(cursor_));
    dict.Set("merged", merged_);
    dict.Set("items", std::move(collections));
    // Never in plain text: until the keyring has encrypted it, the key
    // isn't written (and a hand-written "sync_key" goes away).
    if (!encrypted_key_.empty()) {
      dict.Set("key", base::Base64Encode(encrypted_key_));
    }
    file_.Write(base::Value(std::move(dict)));
  }

  // ---- Setting up.

  void OnClaimed(GURL server,
                 sync::SyncKey key,
                 SyncDone done,
                 Response response) {
    setup_loader_.reset();
    std::optional<std::u16string> error;
    switch (response.status) {
      case 200:
        break;
      case 0:
        error = Unreachable(server);
        break;
      case 403:
        error = u"That setup code is wrong. It's in the server's log and in "
                u"its data folder, in the file setup-code.";
        break;
      case 409:
        error = u"This server is already set up. Join it with the sync key "
                u"from a device that syncs.";
        break;
      case 429:
        error = u"Too many wrong setup codes. Restart mori-sync for a new "
                u"one.";
        break;
      default:
        error = u"The server didn't accept the setup (HTTP " +
                base::NumberToString16(response.status) + u").";
    }
    if (!error && !IsMoriSync(response)) {
      error = u"That address doesn't answer like a mori-sync server.";
    }
    if (error) {
      std::move(done).Run(error);
      return;
    }
    Configure(server, key);
    std::move(done).Run(std::nullopt);
  }

  void OnJoinChecked(GURL server,
                     sync::SyncKey key,
                     SyncDone done,
                     Response response) {
    setup_loader_.reset();
    std::optional<std::u16string> error;
    switch (response.status) {
      case 200:
        if (!response.Json() || !response.Json()->FindList("records")) {
          error = u"That address doesn't answer like a mori-sync server.";
        }
        break;
      case 0:
        error = Unreachable(server);
        break;
      case 401:
        error = u"That sync key doesn't belong to this server.";
        break;
      case 409:
        error = u"This server isn't set up yet. Use Set Up with the setup "
                u"code it printed.";
        break;
      default:
        error = u"The server answered with HTTP " +
                base::NumberToString16(response.status) + u".";
    }
    if (error) {
      std::move(done).Run(error);
      return;
    }
    Configure(server, key);
    std::move(done).Run(std::nullopt);
  }

  static bool IsMoriSync(const Response& response) {
    std::optional<base::DictValue> json = response.Json();
    return json && json->FindBool("claimed").value_or(false);
  }

  void Configure(const GURL& server, const sync::SyncKey& key) {
    Stop();
    server_ = server;
    clock_ = std::make_unique<sync::Clock>(sync::NewDeviceId());
    cursor_ = 0;
    merged_ = false;
    items_.clear();
    loaded_ = true;
    SetKey(key);
    SetState(SyncStatus::State::kStarting);
    start_requested_ = true;
    MaybeRun();
  }

  // ---- Running.

  void MaybeRun() {
    if (running_ || shutting_down_ || !loaded_ || !start_requested_ ||
        !key_ || !server_.is_valid()) {
      return;
    }
    running_ = true;
    retry_delay_ = kFirstRetry;
    if (sources_.empty()) {
      sources_ = CreateSyncSources(profile_);
      for (auto& source : sources_) {
        source_subscriptions_.push_back(source->AddChangedCallback(
            base::BindRepeating(&SyncService::OnLocalChange,
                                weak_factory_.GetWeakPtr())));
      }
    }
    // Pull once every source has loaded its data.
    pending_ready_ = sources_.size();
    for (auto& source : sources_) {
      source->WhenReady(base::BindOnce(&SyncService::OnSourceReady,
                                       weak_factory_.GetWeakPtr()));
    }
  }

  void OnSourceReady() {
    if (pending_ready_ && --pending_ready_ == 0 && running_) {
      sources_ready_ = true;
      SetState(SyncStatus::State::kSyncing);
      Pull(/*wait=*/false);
    }
  }

  SyncSource* SourceFor(const std::string& collection) {
    for (auto& source : sources_) {
      if (collection == source->collection()) {
        return source.get();
      }
    }
    return nullptr;
  }

  void OnLocalChange() {
    if (running_ && sources_ready_ && merged_) {
      push_timer_.Start(FROM_HERE, kPushDelay,
                        base::BindOnce(&SyncService::Push,
                                       weak_factory_.GetWeakPtr()));
    }
  }

  void Pull(bool wait) {
    std::string query = "v1/changes?since=" + base::NumberToString(cursor_) +
                        "&limit=" + base::NumberToString(kBatch);
    if (wait) {
      query += "&wait=" + base::NumberToString(kLongPollSeconds);
    }
    poll_loader_ = Send(
        profile_, server_.Resolve(query), "GET", keys_.token, std::nullopt,
        wait ? base::Seconds(kLongPollSeconds + 20) : base::Seconds(30),
        base::BindOnce(&SyncService::OnPulled, weak_factory_.GetWeakPtr()));
  }

  void OnPulled(Response response) {
    poll_loader_.reset();
    std::optional<base::DictValue> json = response.Json();
    const base::ListValue* records = json ? json->FindList("records") : nullptr;
    const std::optional<double> seq = json ? json->FindDouble("seq")
                                           : std::nullopt;
    if (response.status != 200 || !records || !seq) {
      FailRequest(response);
      return;
    }
    if (!ApplyRecords(*records)) {
      return;
    }
    cursor_ = static_cast<int64_t>(*seq);
    Save();
    if (json->FindBool("more").value_or(false)) {
      Pull(/*wait=*/false);
      return;
    }
    retry_delay_ = kFirstRetry;
    if (!merged_) {
      // Everything the server had is here: now send what only this device
      // has, and from here on, every edit.
      merged_ = true;
      Save();
    }
    Push();
    MarkSynced();
    Pull(/*wait=*/true);
  }

  // False when the records can't be read (another sync key).
  bool ApplyRecords(const base::ListValue& records) {
    std::map<std::string, SyncSource::Changes> changes;
    int unreadable = 0;
    for (const base::Value& value : records) {
      const base::DictValue* record = value.GetIfDict();
      const std::string* collection =
          record ? record->FindString("collection") : nullptr;
      const std::string* record_id = record ? record->FindString("id") : nullptr;
      const std::string* version =
          record ? record->FindString("version") : nullptr;
      if (!collection || !record_id || !version ||
          !SourceFor(*collection)) {
        continue;
      }
      auto& items = items_[*collection];
      auto existing = items.find(*record_id);
      if (existing != items.end() && existing->second.version >= *version) {
        continue;
      }
      clock_->Observe(*version);
      if (record->FindBool("deleted").value_or(false)) {
        Item item;
        if (existing != items.end()) {
          item.id = existing->second.id;
          if (!existing->second.deleted && !item.id.empty()) {
            changes[*collection][item.id] = std::nullopt;
          }
        }
        item.version = *version;
        item.deleted = true;
        items[*record_id] = item;
        continue;
      }
      const std::string* data = record->FindString("data");
      std::optional<std::string> plain =
          data ? sync::Open(keys_, *collection, *record_id, *version, *data)
               : std::nullopt;
      std::optional<base::DictValue> payload =
          plain ? base::JSONReader::ReadDict(*plain, base::JSON_PARSE_RFC)
                : std::nullopt;
      const std::string* id = payload ? payload->FindString("id") : nullptr;
      base::Value* item_value = payload ? payload->Find("value") : nullptr;
      if (!id || id->empty() || !item_value ||
          sync::RecordId(keys_, *collection, *id) != *record_id) {
        ++unreadable;
        continue;
      }
      items[*record_id] = {*id, *version, sync::ValueHash(*item_value), false,
                           false};
      changes[*collection][*id] = std::move(*item_value);
    }
    for (auto& [collection, collection_changes] : changes) {
      SourceFor(collection)->Apply(collection_changes, !merged_);
    }
    if (unreadable) {
      Stop();
      Fail(u"This device's sync key can't read what's on the server. Turn "
           u"sync off, then join again with the key from a device that "
           u"syncs.");
      return false;
    }
    return true;
  }

  // Compares what each source has with what was last synced, and marks
  // edits as dirty with new versions. Returns the current values of dirty
  // items, by collection and record id.
  std::map<std::string, std::map<std::string, base::Value>> Diff() {
    std::map<std::string, std::map<std::string, base::Value>> values;
    const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
    for (auto& source : sources_) {
      const std::string collection = source->collection();
      auto& items = items_[collection];
      std::set<std::string> present;
      for (auto& [id, value] : source->Items()) {
        const std::string record_id = sync::RecordId(keys_, collection, id);
        present.insert(record_id);
        const std::string hash = sync::ValueHash(value);
        Item& item = items[record_id];
        if (item.version.empty() || item.deleted || item.hash != hash) {
          item = {id, clock_->Next(now), hash, false, true};
        }
        if (item.dirty) {
          values[collection][record_id] = std::move(value);
        }
      }
      for (auto& [record_id, item] : items) {
        if (!present.contains(record_id) && !item.deleted &&
            !item.id.empty()) {
          item.deleted = true;
          item.hash.clear();
          item.version = clock_->Next(now);
          item.dirty = true;
        }
      }
    }
    return values;
  }

  void Push() {
    if (!running_ || !sources_ready_ || !merged_) {
      return;
    }
    if (pushing_) {
      push_again_ = true;
      return;
    }
    push_timer_.Stop();
    auto values = Diff();
    base::ListValue records;
    std::vector<std::tuple<std::string, std::string, std::string>> sent;
    for (const auto& [collection, items] : items_) {
      for (const auto& [record_id, item] : items) {
        if (!item.dirty || records.size() >= kBatch) {
          continue;
        }
        base::DictValue record;
        record.Set("collection", collection);
        record.Set("id", record_id);
        record.Set("version", item.version);
        if (item.deleted) {
          record.Set("deleted", true);
        } else {
          auto collection_values = values.find(collection);
          if (collection_values == values.end()) {
            continue;
          }
          auto value = collection_values->second.find(record_id);
          if (value == collection_values->second.end()) {
            continue;
          }
          std::string plain;
          base::JSONWriter::Write(
              base::Value(base::DictValue()
                              .Set("id", item.id)
                              .Set("value", value->second.Clone())),
              &plain);
          record.Set("data", sync::Seal(keys_, collection, record_id,
                                        item.version, plain));
        }
        records.Append(std::move(record));
        sent.emplace_back(collection, record_id, item.version);
      }
    }
    Save();
    if (records.empty()) {
      return;
    }
    std::string body;
    base::JSONWriter::Write(
        base::Value(base::DictValue().Set("records", std::move(records))),
        &body);
    pushing_ = true;
    SetState(SyncStatus::State::kSyncing);
    push_loader_ = Send(
        profile_, server_.Resolve("v1/changes"), "POST", keys_.token,
        std::move(body), base::Seconds(60),
        base::BindOnce(&SyncService::OnPushed, weak_factory_.GetWeakPtr(),
                       std::move(sent)));
  }

  void OnPushed(
      std::vector<std::tuple<std::string, std::string, std::string>> sent,
      Response response) {
    push_loader_.reset();
    pushing_ = false;
    if (response.status != 200 || !response.Json()) {
      FailRequest(response);
      return;
    }
    // Accepted, or stale (the server has a newer edit, which the next pull
    // brings): either way it's no longer this device's to send.
    for (const auto& [collection, record_id, version] : sent) {
      auto& items = items_[collection];
      auto it = items.find(record_id);
      if (it != items.end() && it->second.version == version) {
        it->second.dirty = false;
      }
    }
    Save();
    retry_delay_ = kFirstRetry;
    bool more = push_again_;
    for (const auto& [collection, items] : items_) {
      for (const auto& [record_id, item] : items) {
        more = more || item.dirty;
      }
    }
    push_again_ = false;
    if (more) {
      Push();
    } else {
      MarkSynced();
    }
  }

  void FailRequest(const Response& response) {
    if (!running_) {
      return;
    }
    std::u16string error;
    switch (response.status) {
      case 0:
        error = Unreachable(server_);
        break;
      case 401:
        error = u"The server no longer accepts this device's sync key (was "
                u"it reset?). Turn sync off, then set it up or join again.";
        break;
      case 409:
        error = u"The server was reset. Turn sync off, then set it up "
                u"again.";
        break;
      default:
        error = u"The server answered with HTTP " +
                base::NumberToString16(response.status) + u".";
    }
    Fail(error);
    // Try again later; whatever is in flight is dropped, then redone.
    poll_loader_.reset();
    push_loader_.reset();
    pushing_ = false;
    retry_timer_.Start(FROM_HERE, retry_delay_,
                       base::BindOnce(&SyncService::Pull,
                                      weak_factory_.GetWeakPtr(), false));
    retry_delay_ = std::min(retry_delay_ * 2, kMaxRetry);
  }

  void MarkSynced() {
    if (pushing_) {
      return;
    }
    status_.last_synced = base::Time::Now();
    SetState(SyncStatus::State::kSynced);
  }

  void Fail(const std::u16string& error) {
    LOG(WARNING) << "Mori Sync: " << error;
    status_.error = error;
    SetState(SyncStatus::State::kError);
  }

  void SetState(SyncStatus::State state) {
    if (state != SyncStatus::State::kError) {
      status_.error.clear();
    }
    status_.state = state;
    status_.server = server_.is_valid() ? server_.spec() : std::string();
    status_callbacks_.Notify();
  }

  raw_ptr<Profile> profile_;
  base::ScopedObservation<Profile, ProfileObserver> observation_{this};
  bool loaded_ = false;
  bool start_requested_ = false;
  bool running_ = false;
  bool shutting_down_ = false;
  bool sources_ready_ = false;
  size_t pending_ready_ = 0;

  GURL server_;
  std::optional<sync::SyncKey> key_;
  sync::Keys keys_;
  // The key as the keyring encrypted it, to write to disk.
  std::string encrypted_key_;
  scoped_refptr<os_crypt_async::Encryptor> encryptor_;
  std::unique_ptr<sync::Clock> clock_;
  int64_t cursor_ = 0;
  // Whether this device finished its first sync (merging what it had).
  bool merged_ = false;
  // Collection -> record id -> item.
  std::map<std::string, std::map<std::string, Item>> items_;

  std::vector<std::unique_ptr<SyncSource>> sources_;
  std::vector<base::CallbackListSubscription> source_subscriptions_;

  std::unique_ptr<network::SimpleURLLoader> setup_loader_;
  std::unique_ptr<network::SimpleURLLoader> poll_loader_;
  std::unique_ptr<network::SimpleURLLoader> push_loader_;
  bool pushing_ = false;
  bool push_again_ = false;
  base::OneShotTimer push_timer_;
  base::OneShotTimer retry_timer_;
  base::TimeDelta retry_delay_ = kFirstRetry;

  SyncStatus status_;
  base::RepeatingClosureList status_callbacks_;
  // Last: its load callback uses the members above.
  JsonFile file_;
  base::WeakPtrFactory<SyncService> weak_factory_{this};
};

}  // namespace

void StartSync(Profile* profile) {
  if (SyncService* service = SyncService::For(profile)) {
    service->Start();
  }
}

SyncStatus GetSyncStatus(Profile* profile) {
  SyncService* service = SyncService::For(profile);
  return service ? service->status() : SyncStatus();
}

base::CallbackListSubscription AddSyncStatusCallback(
    Profile* profile,
    base::RepeatingClosure changed) {
  SyncService* service = SyncService::For(profile);
  return service ? service->AddStatusCallback(std::move(changed))
                 : base::CallbackListSubscription();
}

void SetUpSync(Profile* profile,
               const std::string& server,
               const std::string& setup_code,
               SyncDone done) {
  if (SyncService* service = SyncService::For(profile)) {
    service->SetUp(server, setup_code, std::move(done));
  } else {
    std::move(done).Run(u"This profile can't sync.");
  }
}

void JoinSync(Profile* profile,
              const std::string& server,
              const std::string& sync_key,
              SyncDone done) {
  if (SyncService* service = SyncService::For(profile)) {
    service->Join(server, sync_key, std::move(done));
  } else {
    std::move(done).Run(u"This profile can't sync.");
  }
}

void TurnOffSync(Profile* profile) {
  if (SyncService* service = SyncService::For(profile)) {
    service->TurnOff();
  }
}

std::string GetSyncKey(Profile* profile) {
  SyncService* service = SyncService::For(profile);
  return service ? service->FormattedKey() : std::string();
}

void SyncNow(Profile* profile) {
  if (SyncService* service = SyncService::For(profile)) {
    service->SyncNow();
  }
}

}  // namespace mori
