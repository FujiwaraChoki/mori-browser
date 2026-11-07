#include "chrome/browser/ui/views/mori/mori_sync_core.h"

#include <iostream>

#include "base/check.h"
#include "base/check_op.h"

namespace {
using namespace mori::sync;

void KeyRoundTrip() {
  const SyncKey key = NewSyncKey();
  const std::string text = FormatSyncKey(key);
  // 52 characters in 13 groups of four.
  CHECK_EQ(text.size(), 52u + 12u);
  CHECK_EQ(text[4], '-');
  CHECK(ParseSyncKey(text) == key);
  std::string sloppy = base::ToLowerASCII(text);
  sloppy.insert(10, "  ");
  CHECK(ParseSyncKey(sloppy) == key);
  CHECK(!ParseSyncKey(text.substr(0, text.size() - 1)));
  CHECK(!ParseSyncKey(""));
  CHECK(!ParseSyncKey(std::string(52, '1')));  // '1' isn't base32.
  CHECK(NewSyncKey() != key);
}

void KeysAreStableAndSeparate() {
  const SyncKey key = NewSyncKey();
  const Keys a = DeriveKeys(key);
  const Keys b = DeriveKeys(key);
  CHECK(a.encrypt == b.encrypt);
  CHECK_EQ(a.token, b.token);
  CHECK(a.encrypt != a.ids);
  CHECK_EQ(a.token.size(), 64u);
  CHECK_NE(TokenHash(a.token), a.token);
  CHECK_EQ(TokenHash(a.token).size(), 64u);
  const Keys other = DeriveKeys(NewSyncKey());
  CHECK_NE(other.token, a.token);
  // Record ids hide the real id, are stable, and differ per collection.
  const std::string id = RecordId(a, "boosts", "example.com");
  CHECK_EQ(id.size(), 32u);
  CHECK_EQ(id, RecordId(b, "boosts", "example.com"));
  CHECK_NE(id, RecordId(a, "theme", "example.com"));
  CHECK_NE(id, RecordId(other, "boosts", "example.com"));
  CHECK_EQ(id.find("example"), std::string::npos);
}

void SealAndOpen() {
  const Keys keys = DeriveKeys(NewSyncKey());
  const std::string v1 = "0000000001000-0000-00000000000000aa";
  const std::string v2 = "0000000002000-0000-00000000000000aa";
  const std::string sealed = Seal(keys, "boosts", "abc", v1, "{\"x\":1}");
  CHECK_EQ(sealed.find("\"x\""), std::string::npos);
  CHECK(Open(keys, "boosts", "abc", v1, sealed) == "{\"x\":1}");
  // A fresh nonce each time.
  CHECK_NE(sealed, Seal(keys, "boosts", "abc", v1, "{\"x\":1}"));
  // Moved to another record or collection, passed off as a newer version,
  // or another key: unreadable.
  CHECK(!Open(keys, "boosts", "abd", v1, sealed));
  CHECK(!Open(keys, "theme", "abc", v1, sealed));
  CHECK(!Open(keys, "boosts", "abc", v2, sealed));
  CHECK(!Open(DeriveKeys(NewSyncKey()), "boosts", "abc", v1, sealed));
  // Tampered or truncated.
  std::string raw;
  CHECK(base::Base64Decode(sealed, &raw));
  raw[raw.size() - 1] ^= 1;
  CHECK(!Open(keys, "boosts", "abc", v1, base::Base64Encode(raw)));
  CHECK(!Open(keys, "boosts", "abc", v1, "AAAA"));
  CHECK(!Open(keys, "boosts", "abc", v1, "not base64!"));
}

void ClockOrders() {
  Clock clock("00000000000000aa");
  const std::string a = clock.Next(1000);
  const std::string b = clock.Next(1000);
  const std::string c = clock.Next(999);  // The system clock went back.
  CHECK_LT(a, b);
  CHECK_LT(b, c);
  CHECK_EQ(a, "0000000001000-0000-00000000000000aa");
  // Seeing a later version from another device puts the clock past it.
  clock.Observe("0000000005000-0003-00000000000000bb");
  const std::string d = clock.Next(2000);
  CHECK_GT(d, std::string("0000000005000-0003-00000000000000bb"));
  CHECK_EQ(d.substr(0, 18), "0000000005000-0004");
  CHECK_EQ(clock.Current(), d);
  // Restored from Current(), it carries on after it.
  Clock restored("00000000000000aa");
  restored.Observe(clock.Current());
  CHECK_GT(restored.Next(0), d);
  // Garbage is ignored.
  clock.Observe("yesterday");
  clock.Observe("");
  CHECK_GT(clock.Next(0), d);
}

void OnlyTailscale() {
  for (const char* ok :
       {"http://100.64.0.1:8787/", "http://100.127.255.254/",
        "http://[fd7a:115c:a1e0::1]:8787/", "http://myserver:8787/",
        "https://myserver.tail1234.ts.net/", "http://127.0.0.1:9/",
        "http://localhost:9/"}) {
    CHECK(IsTailnetHost(GURL(ok))) << ok;
  }
  for (const char* bad :
       {"http://192.168.1.5:8787/", "http://8.8.8.8/", "http://100.128.0.1/",
        "http://example.com/", "ftp://myserver/", "http://u:p@myserver/",
        "http://[2001:db8::1]/", "http://myserver/?x=1", "not a url"}) {
    CHECK(!IsTailnetHost(GURL(bad))) << bad;
  }
  CHECK_EQ(ServerUrl("myserver:8787")->spec(), "http://myserver:8787/");
  CHECK_EQ(ServerUrl(" http://100.64.0.2:8787/sync ")->spec(),
           "http://100.64.0.2:8787/sync/");
  CHECK_EQ(ServerUrl("myserver.tail1.ts.net")->Resolve("v1/status").spec(),
           "http://myserver.tail1.ts.net/v1/status");
  CHECK(!ServerUrl(""));
  CHECK(!ServerUrl("example.com:8787"));
  CHECK(!ServerUrl("192.168.1.2:8787"));
}

using Order = std::vector<std::string>;

void SiblingOrder() {
  CHECK(OrderSiblings({}) == Order());
  CHECK((OrderSiblings({{"c", "b"}, {"a", ""}, {"b", "a"}}) ==
         Order{"a", "b", "c"}));
  // Two devices both inserted after "a": ties by id, each followed by its
  // own chain.
  CHECK((OrderSiblings({{"a", ""}, {"y", "a"}, {"x", "a"}, {"z", "x"}}) ==
         Order{"a", "x", "z", "y"}));
  // A predecessor that is gone: after the main chain, by id.
  CHECK((OrderSiblings({{"a", ""}, {"q", "gone"}, {"b", "a"}}) ==
         Order{"a", "b", "q"}));
  // A cycle still yields every sibling once.
  const Order cycle = OrderSiblings({{"a", "b"}, {"b", "a"}, {"c", ""}});
  CHECK_EQ(cycle.size(), 3u);
  CHECK_EQ(cycle[0], "c");
  // A long chain must not recurse.
  std::vector<std::pair<std::string, std::string>> chain;
  std::string prev;
  for (int i = 0; i < 100000; ++i) {
    std::string id = base::NumberToString(i);
    chain.emplace_back(id, prev);
    prev = id;
  }
  const Order long_order = OrderSiblings(chain);
  CHECK_EQ(long_order.size(), 100000u);
  CHECK_EQ(long_order.back(), "99999");
}

void HashesNoticeEdits() {
  base::DictValue a =
      base::DictValue().Set("title", "One").Set("url", "https://a.test/");
  base::DictValue b =
      base::DictValue().Set("url", "https://a.test/").Set("title", "One");
  CHECK_EQ(ValueHash(base::Value(a.Clone())), ValueHash(base::Value(b.Clone())));
  b.Set("title", "Two");
  CHECK_NE(ValueHash(base::Value(a.Clone())), ValueHash(base::Value(std::move(b))));
}
}  // namespace

int main() {
  KeyRoundTrip();
  KeysAreStableAndSeparate();
  SealAndOpen();
  ClockOrders();
  OnlyTailscale();
  SiblingOrder();
  HashesNoticeEdits();
  std::cout << "Mori sync core tests passed\n";
}
