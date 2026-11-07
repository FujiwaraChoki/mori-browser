// Mori Sync's building blocks that need no browser: the sync key and the
// keys derived from it, record encryption, record versions, the Tailscale
// address check and the order of synced siblings. See docs/SYNC.md.

#ifndef CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_CORE_H_
#define CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_CORE_H_

#include <array>
#include <cinttypes>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/containers/span.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/values.h"
#include "components/base32/base32.h"
#include "crypto/aead.h"
#include "crypto/hash.h"
#include "crypto/hmac.h"
#include "crypto/kdf.h"
#include "crypto/random.h"
#include "net/base/ip_address.h"
#include "url/gurl.h"

namespace mori::sync {

inline constexpr size_t kKeySize = 32;
using SyncKey = std::array<uint8_t, kKeySize>;

// The sync key as people copy it: base32, in groups of four.
inline std::string FormatSyncKey(const SyncKey& key) {
  const std::string plain =
      base32::Base32Encode(key, base32::Base32EncodePolicy::OMIT_PADDING);
  std::string out;
  for (size_t i = 0; i < plain.size(); ++i) {
    if (i && i % 4 == 0) {
      out += '-';
    }
    out += plain[i];
  }
  return out;
}

// Accepts any case, and spaces or dashes anywhere.
inline std::optional<SyncKey> ParseSyncKey(std::string_view text) {
  std::string plain;
  for (char c : text) {
    if (c == '-' || base::IsAsciiWhitespace(c)) {
      continue;
    }
    plain += base::ToUpperASCII(c);
  }
  // 32 bytes are 52 base32 characters; padding makes 56.
  if (plain.size() != 52) {
    return std::nullopt;
  }
  plain += "====";
  const std::vector<uint8_t> bytes = base32::Base32Decode(plain);
  if (bytes.size() != kKeySize) {
    return std::nullopt;
  }
  SyncKey key;
  std::copy(bytes.begin(), bytes.end(), key.begin());
  return key;
}

inline SyncKey NewSyncKey() {
  return crypto::RandBytesAsArray<kKeySize>();
}

// Everything comes from the one sync key, so a device that has it needs
// nothing else: one key encrypts records, one hides their ids from the
// server, and a token proves the device to the server.
struct Keys {
  std::array<uint8_t, 32> encrypt;
  std::array<uint8_t, 32> ids;
  std::string token;
};

inline std::array<uint8_t, 32> Derive(const SyncKey& key,
                                      std::string_view info) {
  static constexpr std::string_view kSalt = "mori-sync v1";
  return crypto::kdf::Hkdf<32>(crypto::hash::kSha256, key,
                               base::as_byte_span(kSalt),
                               base::as_byte_span(info));
}

inline Keys DeriveKeys(const SyncKey& key) {
  return {Derive(key, "encrypt"), Derive(key, "record ids"),
          base::HexEncodeLower(Derive(key, "server token"))};
}

// The server keeps only this hash of the token.
inline std::string TokenHash(const std::string& token) {
  return base::HexEncodeLower(crypto::hash::Sha256(token));
}

// The id the server sees for an item: an HMAC of its real id (a site, a
// bookmark's UUID), so those stay private.
inline std::string RecordId(const Keys& keys,
                            std::string_view collection,
                            std::string_view natural_id) {
  const std::string data = std::string(collection) + '\n' +
                           std::string(natural_id);
  const auto mac =
      crypto::hmac::SignSha256(keys.ids, base::as_byte_span(data));
  return base::HexEncodeLower(base::span(mac).first<16>());
}

inline std::string AdditionalData(std::string_view collection,
                                  std::string_view record_id,
                                  std::string_view version) {
  return std::string(collection) + '/' + std::string(record_id) + '/' +
         std::string(version);
}

// AES-256-GCM, a random nonce before the ciphertext, all in base64. The
// collection, record id and version are authenticated, so the server can't
// move a record to another item or pass an old one off as new.
inline std::string Seal(const Keys& keys,
                        std::string_view collection,
                        std::string_view record_id,
                        std::string_view version,
                        std::string_view plaintext) {
  crypto::Aead aead(crypto::Aead::AES_256_GCM, keys.encrypt);
  const auto nonce = crypto::RandBytesAsVector(aead.NonceLength());
  const std::string ad = AdditionalData(collection, record_id, version);
  std::vector<uint8_t> sealed = aead.Seal(base::as_byte_span(plaintext), nonce,
                                          base::as_byte_span(ad));
  std::vector<uint8_t> out(nonce);
  out.insert(out.end(), sealed.begin(), sealed.end());
  return base::Base64Encode(out);
}

inline std::optional<std::string> Open(const Keys& keys,
                                       std::string_view collection,
                                       std::string_view record_id,
                                       std::string_view version,
                                       std::string_view data) {
  std::string raw;
  if (!base::Base64Decode(data, &raw)) {
    return std::nullopt;
  }
  crypto::Aead aead(crypto::Aead::AES_256_GCM, keys.encrypt);
  if (raw.size() < aead.NonceLength()) {
    return std::nullopt;
  }
  std::string plaintext;
  if (!aead.Open(std::string_view(raw).substr(aead.NonceLength()),
                 std::string_view(raw).substr(0, aead.NonceLength()),
                 AdditionalData(collection, record_id, version),
                 &plaintext)) {
    return std::nullopt;
  }
  return plaintext;
}

// A record's version: a hybrid logical clock (milliseconds, a counter, the
// device), fixed width so that comparing strings compares times. The newer
// version of an item wins. The clock never runs behind a version it saw, so
// an edit made after seeing another device's edit wins even if this
// device's clock is slow.
class Clock {
 public:
  explicit Clock(std::string device) : device_(std::move(device)) {}

  std::string Next(int64_t now_ms) {
    if (now_ms > ms_) {
      ms_ = now_ms;
      counter_ = 0;
    } else if (++counter_ > 0xFFFF) {
      ++ms_;
      counter_ = 0;
    }
    return base::StringPrintf("%013" PRId64 "-%04x-%s", ms_, counter_,
                              device_.c_str());
  }

  void Observe(std::string_view version) {
    int64_t ms = 0;
    uint32_t counter = 0;
    if (version.size() < 19 || version[13] != '-' || version[18] != '-' ||
        !base::StringToInt64(version.substr(0, 13), &ms) ||
        !base::HexStringToUInt(version.substr(14, 4), &counter)) {
      return;
    }
    if (ms > ms_ || (ms == ms_ && static_cast<int>(counter) > counter_)) {
      ms_ = ms;
      counter_ = counter;
    }
  }

  // The latest version made or seen, to carry the clock over restarts.
  std::string Current() const {
    return base::StringPrintf("%013" PRId64 "-%04x-%s", ms_, counter_,
                              device_.c_str());
  }

  const std::string& device() const { return device_; }

 private:
  std::string device_;
  int64_t ms_ = 0;
  int counter_ = 0;
};

inline std::string NewDeviceId() {
  return base::HexEncodeLower(crypto::RandBytesAsArray<8>());
}

// Sync talks only to Tailscale: a 100.64.0.0/10 or fd7a:115c:a1e0::/48
// address, a MagicDNS name (one label, or under .ts.net), or this machine.
// Plain http is fine there, since Tailscale encrypts the connection, and the
// records are encrypted anyway.
inline bool IsTailnetHost(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host() ||
      url.has_username() || url.has_password() || url.has_query() ||
      url.has_ref()) {
    return false;
  }
  const std::string host(url.HostNoBrackets());
  net::IPAddress ip;
  if (ip.AssignFromIPLiteral(host)) {
    if (ip.IsLoopback()) {
      return true;
    }
    net::IPAddress v4_prefix(100, 64, 0, 0);
    net::IPAddress v6_prefix(0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0, 0, 0, 0, 0, 0,
                             0, 0, 0, 0, 0);
    return net::IPAddressMatchesPrefix(ip, v4_prefix, 10) ||
           net::IPAddressMatchesPrefix(ip, v6_prefix, 48);
  }
  const std::string lower = base::ToLowerASCII(host);
  return lower == "localhost" || lower.ends_with(".ts.net") ||
         lower.find('.') == std::string::npos;
}

// Normalises what someone typed ("myserver:8787") into the server's base
// URL, or nothing if it isn't a Tailscale address.
inline std::optional<GURL> ServerUrl(std::string_view typed) {
  std::string text(base::TrimWhitespaceASCII(typed, base::TRIM_ALL));
  if (text.empty()) {
    return std::nullopt;
  }
  if (text.find("://") == std::string::npos) {
    text = "http://" + text;
  }
  GURL url(text);
  if (!IsTailnetHost(url)) {
    return std::nullopt;
  }
  GURL::Replacements replacements;
  std::string path(url.path());
  if (!path.ends_with('/')) {
    path += '/';
  }
  replacements.SetPathStr(path);
  return url.ReplaceComponents(replacements);
}

// The order of synced siblings. Each sibling names the one before it
// ("" for the first). Applying that literally would depend on the order
// records arrive in, so every device rebuilds the same order from the same
// names: chains from the start, ties by id, then whatever lost its place
// (a deleted or missing predecessor, a cycle), by id.
inline std::vector<std::string> OrderSiblings(
    const std::vector<std::pair<std::string, std::string>>& id_and_prev) {
  std::set<std::string> ids;
  for (const auto& [id, prev] : id_and_prev) {
    ids.insert(id);
  }
  std::map<std::string, std::set<std::string>> after;
  std::set<std::string> roots;
  for (const auto& [id, prev] : id_and_prev) {
    if (prev.empty() || prev == id) {
      after[""].insert(id);
    } else if (ids.contains(prev)) {
      after[prev].insert(id);
    } else {
      roots.insert(id);
    }
  }
  std::vector<std::string> order;
  std::set<std::string> placed;
  // Depth first, without recursion: a long list must not overflow.
  auto walk = [&](const std::string& start) {
    std::vector<std::string> stack = {start};
    while (!stack.empty()) {
      const std::string id = stack.back();
      stack.pop_back();
      if (!id.empty()) {
        if (!placed.insert(id).second) {
          continue;
        }
        order.push_back(id);
      }
      auto it = after.find(id);
      if (it == after.end()) {
        continue;
      }
      for (auto child = it->second.rbegin(); child != it->second.rend();
           ++child) {
        if (!placed.contains(*child)) {
          stack.push_back(*child);
        }
      }
    }
  };
  walk("");
  for (const std::string& root : roots) {
    walk(root);
  }
  for (const std::string& id : ids) {
    walk(id);
  }
  return order;
}

// A stable fingerprint of a value, to notice local edits.
inline std::string ValueHash(const base::Value& value) {
  std::string json;
  base::JSONWriter::Write(value, &json);
  return base::HexEncodeLower(
      base::span(crypto::hash::Sha256(json)).first<12>());
}

}  // namespace mori::sync

#endif  // CHROME_BROWSER_UI_VIEWS_MORI_MORI_SYNC_CORE_H_
