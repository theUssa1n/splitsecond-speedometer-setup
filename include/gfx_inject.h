// ---------------------------------------------------------
// GFX INJECTION (shared by dc_params.cpp and ark.cpp)
//
// Injects the speedometer clip into a pristine DialsInfo.gfx, in memory.
// This is the single copy of the payloads and of the injector, so the
// loose-file (dc) and archive (ark) paths can never drift apart.
//
// Output layout is byte-identical to the validated patched movie:
//   - DefineSprite 110 and 111 right after DefineSprite 52
//   - the injected DoAction right after the largest root DoAction
//   - one ExportAssets tag right before the first root placement /
//     frame tag (i.e. at the end of the definitions, before frame 1)
// ---------------------------------------------------------
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace gfxinject {

namespace detail {

// --- payloads injected verbatim (from the known-good patched v7 file) ---
static const char kSprite110Hex[] =
    "6e000100bf112b0000002601010032001abd6ffb007461726765744e616d655f747874"
    "000102000000ff00000f0000000f0000022240000000";
static const char kSprite111Hex[] =
    "6f0019003f03020000000700bf06190000002601006e0007886d635f7461726765744e"
    "616d655465787400bf06210000002e03006e0005a06900401000006d635f7461726765"
    "744e616d65536861646f77009b062605002e00cb000040000d62d7c9806d635f6c696e"
    "65416e696d00400040003f03020000000600ff0a0600000070756c7365008406090300"
    "04400092060d0300c918074601caa4fea06900401003b0400092060d0300c9300e4c03"
    "8ba4bf4c690040100364400092060d0300c948175205ccbb9fbd690040100314400092"
    "060d0300c9601e58078ca4bfa66900401002c4400092060d0300c978255e094c8dff8f"
    "690040100278400093060d0300c9902c640b0dbb8fde40690040100228400093060d03"
    "00c9a8356a0d4db027d8c06900401001d8400093060d0300c9c03c700f0da4bfd34069"
    "0040100188400093060d0300c9d8437610cd995fcd8069004010013c400093060d0300"
    "c9f04a7c128d8defc7c06900401000ec400093060d0300cd0429a0853360a3f0806900"
    "4010009c400093060d0300cd102d2205a3aee3fbc4690040100050400093060d0300cd"
    "1c30a38613ad77fb6869004010000040008d06050300cd2835a506b3ac0afb0c40008d"
    "06050300cd3439268723aa9dfab040008d06050300cd403d2807a3a930fa5840008d06"
    "050300cd4c40298803a7c3f9f840008d06050300cd58442b0883a656f9a040008d0605"
    "0300cd64472c88e3a4e8f94440008d06050300cd704b2e0963a37cf8ec40008d060503"
    "00cd7c4e2f89c3a20ff89040008d06050300cd8851b10a33a0a3f83840000000";
static const char kDoActionHex[] =
    "88c100150064005f6c6576656c30004469616c735f496e666f0073006d635f73706565"
    "64004855445f7370656564436c6970006174746163684d6f766965005370656564456e"
    "73757265005f76697369626c65006d635f7461726765744e616d655465787400746172"
    "6765744e616d655f7478740074657874006d635f7461726765744e616d65536861646f"
    "77006d616e75616c005f78005f79006d635f6c696e65416e696d007466007465787443"
    "6f6c6f72005f787363616c65005f797363616c65009b10005370656564456e73757265"
    "0000007600960400080008011c96020008024e3c96020008001c9601000349129d0200"
    "0500960100033e960400080308001c96020008044e3c96020008031c9601000349129d"
    "02002a00961000072823000008040805070300000008001c9602000806521796040008"
    "0308001c96020008044e1d96020008031c3e8e19005365745370656564000100022a00"
    "017a537472696e670066009609000803070000000008073d3c96020008031c96010003"
    "49129d02000500960100033e96020008031c960400080805014f96020008031c960200"
    "08094e960200080a4e960400080b04014f96020008031c960200080c4e960200080a4e"
    "960400080b04014f8e2c005365745370656564506f736974696f6e4f76657272696465"
    "000200032a000178506f73000279506f730066009609000803070000000008073d3c96"
    "020008031c9601000349129d02000500960100033e96020008031c960400080d05014f"
    "96020008031c960e00080e0700ffffff040107000200000c474f96020008031c960e00"
    "080f0780ffffff040207000100000c474f9b0e00537065656448696465000000350096"
    "0400080308011c96020008024e96020008044e3c96020008031c960100034912129d02"
    "000e0096020008031c960400080805004f9b0f0053706565645374796c65000000dc00"
    "960400080008011c96020008024e3c96020008001c9601000349129d02000500960100"
    "033e960400080308001c96020008044e3c96020008031c9601000349129d0200050096"
    "0100033e96020008031c96020008104e960100034912129d0200140096020008031c96"
    "020008104e960400080805004f960400081108031c96020008094e960200080a4e3c96"
    "020008111c960100034912129d0200110096020008111c960700081207ffffff004f96"
    "020008031c96020008094e960700081307960000004f96020008031c96020008094e96"
    "0700081407960000004f00";
static const char kExportHex[] = "01006f004855445f7370656564436c697000";

inline std::vector<std::uint8_t> HexVec(const char* s) {
    std::vector<std::uint8_t> v;
    const std::size_t n = std::strlen(s);
    auto nib = [](char c) -> int {
        return (c >= '0' && c <= '9') ? c - '0' : (c | 0x20) - 'a' + 10;
    };
    for (std::size_t i = 0; i + 1 < n; i += 2)
        v.push_back(static_cast<std::uint8_t>((nib(s[i]) << 4) | nib(s[i + 1])));
    return v;
}

inline void PushTag(std::vector<std::uint8_t>& out, unsigned type,
                    const std::vector<std::uint8_t>& body) {
    const std::size_t len = body.size();
    if (len < 63) {
        const unsigned h = (type << 6) | static_cast<unsigned>(len);
        out.push_back(static_cast<std::uint8_t>(h & 0xFF));
        out.push_back(static_cast<std::uint8_t>((h >> 8) & 0xFF));
    } else {
        const unsigned h = (type << 6) | 63u;
        out.push_back(static_cast<std::uint8_t>(h & 0xFF));
        out.push_back(static_cast<std::uint8_t>((h >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>(len & 0xFF));
        out.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((len >> 16) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((len >> 24) & 0xFF));
    }
    out.insert(out.end(), body.begin(), body.end());
}

// True when the NUL-terminated string `s` (the terminator included, so that
// "SetSpeed" does not match inside "SetSpeedPositionOverride") occurs in d.
inline bool ContainsZ(const std::uint8_t* d, std::size_t n, const char* s) {
    const std::size_t len = std::strlen(s) + 1;
    if (n < len) return false;
    for (std::size_t i = 0; i + len <= n; ++i)
        if (d[i] == static_cast<std::uint8_t>(s[0]) && std::memcmp(d + i, s, len) == 0)
            return true;
    return false;
}

struct Tag {
    unsigned type;
    std::size_t hs;  // header start
    std::size_t bs;  // body start
    std::size_t bl;  // body length
};

inline bool IsCharacterTag(unsigned type) {
    switch (type) {
    case 2: case 6: case 7: case 10: case 11: case 14: case 20: case 21: case 22:
    case 32: case 33: case 34: case 35: case 36: case 37: case 39: case 46: case 48:
    case 60: case 75: case 83: case 84: case 87: case 91: case 1001:
        return true;
    default:
        return false;
    }
}

// Tags that start the first frame's display list: the ExportAssets tag goes
// in front of the first one of them.
inline bool IsFrameStartTag(unsigned type) {
    return type == 1 || type == 4 || type == 5 || type == 26 || type == 28 ||
           type == 43 || type == 70;
}

}  // namespace detail

// How much of the speedometer a movie already carries.
enum class Sig {
    None,      // pristine: none of our names present
    Outdated,  // some of our names, but not everything this mod version needs
    Current,   // everything this mod version calls is present
};

// The names the current mod calls into / relies on.
inline Sig Classify(const std::uint8_t* d, std::size_t n) {
    static const char* const kNeeded[] = {
        "SetSpeed", "SetSpeedPositionOverride", "SpeedStyle", "SpeedHide",
        "SpeedEnsure", "HUD_speedClip", "mc_speed",
    };
    int present = 0;
    const int total = static_cast<int>(sizeof(kNeeded) / sizeof(kNeeded[0]));
    for (const char* name : kNeeded)
        if (detail::ContainsZ(d, n, name)) ++present;
    if (present == 0) return Sig::None;
    return present == total ? Sig::Current : Sig::Outdated;
}

inline Sig Classify(const std::vector<std::uint8_t>& d) {
    return Classify(d.data(), d.size());
}

// Injects the speedometer into a pristine, uncompressed GFX. Refuses (with a
// message in `error`, `out` left empty) anything it cannot prove it understands:
// compressed or truncated movies, movies that already carry our names, and
// movies where the character ids we use are taken.
inline bool Inject(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& out,
                   std::string& error) {
    using namespace detail;
    out.clear();

    if (src.size() < 12) { error = "file too small to be a GFX movie"; return false; }
    if (src[0] == 'C' && src[1] == 'F' && src[2] == 'X') {
        error = "compressed GFX (CFX) is not supported";
        return false;
    }
    if (!(src[0] == 'G' && src[1] == 'F' && src[2] == 'X')) {
        error = "not an uncompressed GFX file";
        return false;
    }
    if (Classify(src) != Sig::None) {
        error = "the movie already contains (part of) the speedometer";
        return false;
    }

    const std::uint32_t declared = static_cast<std::uint32_t>(src[4]) |
                                   (static_cast<std::uint32_t>(src[5]) << 8) |
                                   (static_cast<std::uint32_t>(src[6]) << 16) |
                                   (static_cast<std::uint32_t>(src[7]) << 24);
    if (declared > src.size()) { error = "the movie is truncated"; return false; }

    const unsigned nbits = static_cast<unsigned>(src[8] >> 3);
    std::size_t p = 8 + (5 + 4 * static_cast<std::size_t>(nbits) + 7) / 8 + 4;
    if (p + 2 > src.size()) { error = "bad movie header"; return false; }

    std::vector<Tag> tags;
    bool sawEnd = false;
    while (p + 2 <= src.size()) {
        Tag t;
        t.hs = p;
        const unsigned h = static_cast<unsigned>(src[p]) | (static_cast<unsigned>(src[p + 1]) << 8);
        p += 2;
        t.type = h >> 6;
        std::size_t len = h & 63u;
        if (len == 63) {
            if (p + 4 > src.size()) { error = "truncated tag header"; return false; }
            len = static_cast<std::size_t>(src[p]) |
                  (static_cast<std::size_t>(src[p + 1]) << 8) |
                  (static_cast<std::size_t>(src[p + 2]) << 16) |
                  (static_cast<std::size_t>(src[p + 3]) << 24);
            p += 4;
        }
        if (len > src.size() - p) { error = "a tag runs past the end of the file"; return false; }
        t.bs = p;
        t.bl = len;
        tags.push_back(t);
        p += len;
        if (t.type == 0) { sawEnd = true; break; }
    }
    if (!sawEnd) { error = "the movie has no End tag"; return false; }
    const std::size_t trailingStart = p;

    int sprite52 = -1, bigDo = -1, exportBefore = -1;
    std::size_t bigLen = 0;
    for (int i = 0; i < static_cast<int>(tags.size()); ++i) {
        const Tag& t = tags[static_cast<std::size_t>(i)];
        if (IsCharacterTag(t.type) && t.bl >= 2) {
            const unsigned id = static_cast<unsigned>(src[t.bs]) |
                                (static_cast<unsigned>(src[t.bs + 1]) << 8);
            if (id == 110 || id == 111) {
                error = "character id 110/111 is already used in this movie";
                return false;
            }
            if (t.type == 39 && id == 52) sprite52 = i;
        } else if (t.type == 12) {
            if (t.bl > bigLen) { bigLen = t.bl; bigDo = i; }
        }
        if (exportBefore < 0 && IsFrameStartTag(t.type)) exportBefore = i;
    }
    if (sprite52 < 0) { error = "sprite 52 not found"; return false; }
    if (bigDo < 0) { error = "root DoAction not found"; return false; }
    // The End tag is the last tag; "before End" when no frame tag exists.
    if (exportBefore < 0) exportBefore = static_cast<int>(tags.size()) - 1;

    const std::vector<std::uint8_t> sprite110 = HexVec(kSprite110Hex);
    const std::vector<std::uint8_t> sprite111 = HexVec(kSprite111Hex);
    const std::vector<std::uint8_t> doaction = HexVec(kDoActionHex);
    const std::vector<std::uint8_t> exp = HexVec(kExportHex);

    out.insert(out.end(), src.begin(), src.begin() + static_cast<std::ptrdiff_t>(tags.front().hs));
    for (int i = 0; i < static_cast<int>(tags.size()); ++i) {
        const Tag& t = tags[static_cast<std::size_t>(i)];
        if (t.type == 0) continue;
        if (i == exportBefore) PushTag(out, 56, exp);
        out.insert(out.end(), src.begin() + static_cast<std::ptrdiff_t>(t.hs),
                   src.begin() + static_cast<std::ptrdiff_t>(t.bs + t.bl));
        if (i == sprite52) { PushTag(out, 39, sprite110); PushTag(out, 39, sprite111); }
        if (i == bigDo) PushTag(out, 12, doaction);
    }
    if (exportBefore == static_cast<int>(tags.size()) - 1) PushTag(out, 56, exp);
    PushTag(out, 0, std::vector<std::uint8_t>());
    // Whatever followed the End tag in the original is kept as it was.
    out.insert(out.end(), src.begin() + static_cast<std::ptrdiff_t>(trailingStart), src.end());

    if (out.size() > 0xFFFFFFFFull) { out.clear(); error = "the result is too large"; return false; }
    const std::uint32_t total = static_cast<std::uint32_t>(out.size());
    out[4] = static_cast<std::uint8_t>(total & 0xFF);
    out[5] = static_cast<std::uint8_t>((total >> 8) & 0xFF);
    out[6] = static_cast<std::uint8_t>((total >> 16) & 0xFF);
    out[7] = static_cast<std::uint8_t>((total >> 24) & 0xFF);
    return true;
}

}  // namespace gfxinject
