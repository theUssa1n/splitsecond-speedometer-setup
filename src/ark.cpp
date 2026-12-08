#include "ark.h"

#include "gfx_inject.h"
#include "resource.h"
#include "speed_rules.h"
#include "wpath.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ark {
namespace {

// ---------------------------------------------------------
// PATHS
// ---------------------------------------------------------
std::string fileName(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool fileExists(const std::string& path) {
    return wpath::IsFile(path);
}

// ---------------------------------------------------------
// THE ARK HASH
// ---------------------------------------------------------
// The game looks an entry up by hash, and the hash is folded over the path
// in lower case: t = c + t * 31.
std::uint32_t pathHash(const char* path) {
    std::uint32_t value = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(path); *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 32);
        value = static_cast<std::uint32_t>(c) + value * 31u;
    }
    return value;
}

// ---------------------------------------------------------
// ARK STRUCTURES
// ---------------------------------------------------------
struct Header {
    std::uint32_t magic;     // 0x00010000
    std::uint32_t hdrLen;    // 16 + 20 * count
    std::uint32_t count;
    std::uint32_t unknown;   // always 16
    std::uint32_t strCount;  // always 0
    std::uint32_t strOffset; // == hdrLen
};

// The game's lzss, as the ark stores it: the first four bytes hold the length
// the block decompresses to.
//
// `expectedLen` is the decompressed length the entry table records (0 = unknown).
// The decoder runs to the end of the input, so padding bytes after the real
// data would otherwise decode into trailing garbage; the result is cut to the
// recorded length.
// NOTE: the window starts zero-filled. The classic Okumura LZSS starts it
// space-filled (0x20); compare against a known compressed entry from the
// archive before relying on matches that point into the initial window.
bool lzssDecompress(const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out,
                    std::uint32_t expectedLen) {
    if (in.size() < 4) return false;

    out.clear();
    out.reserve(in.size() * 2);

    std::uint8_t window[4096] = {};
    std::size_t windowPos = 4078;
    std::size_t i = 4;
    std::uint32_t flags = 0;
    int flagCount = 0;

    while (i < in.size()) {
        if (flagCount == 0) {
            flags = in[i++];
            flagCount = 8;
        }
        if (flags & 1u) {
            if (i >= in.size()) break;
            const std::uint8_t byte = in[i++];
            out.push_back(byte);
            window[windowPos] = byte;
            windowPos = (windowPos + 1) & 0xFFF;
        } else {
            if (i + 2 > in.size()) break;
            const std::uint32_t b0 = in[i];
            const std::uint32_t b1 = in[i + 1];
            i += 2;
            const std::size_t offset = b0 | ((b1 & 0xF0u) << 4);
            const std::size_t length = (b1 & 0x0Fu) + 3;
            for (std::size_t k = 0; k < length; ++k) {
                const std::uint8_t byte = window[(offset + k) & 0xFFF];
                out.push_back(byte);
                window[windowPos] = byte;
                windowPos = (windowPos + 1) & 0xFFF;
            }
        }
        flags >>= 1;
        --flagCount;
    }
    if (expectedLen != 0 && out.size() > expectedLen) out.resize(expectedLen);
    return true;
}

// ---------------------------------------------------------
// EDITING ONE .PARAMS FILE
// ---------------------------------------------------------
// The camera-section rules (Target tag + Speed seed) come from the shared
// speed_rules.h so dc_params.cpp and ark.cpp can never drift apart.
// Bonnet keeps whatever the game shipped with, so it has no rule.

// Additive-only setup: we never modify any key the game already ships with. The
// game's own element values (Target Player X/Y, Enable flags, ...) are left
// exactly as-is. We only add / ensure our OWN Speed keys exist.
const char* kSpeedEnableKey  = "Enable Speed Element";
const char* kSpeedXKey       = "Speed Element X";
const char* kSpeedYKey       = "Speed Element Y";
const char* kIndent    = "\t";

// Any "/Something/Leaf:" line starts a new section (whatever its root).
bool isSectionHeader(const std::string& line) {
    if (line.empty() || line[0] != '/') return false;
    const std::size_t end = line.find_last_not_of(" \t\r\n");
    return end != std::string::npos && line[end] == ':';
}

// "'Some Key' = 1.0 (0.0, 1.0);"  ->  "Some Key"
bool lineKey(const std::string& line, std::string& key) {
    const std::size_t open = line.find('\'');
    if (open == std::string::npos) return false;

    const std::size_t close = line.find('\'', open + 1);
    if (close == std::string::npos) return false;

    if (line.find('=', close + 1) == std::string::npos) return false;

    key = line.substr(open + 1, close - open - 1);
    return true;
}

void setKey(std::vector<std::string>& body, const std::string& key,
            const std::string& desired, bool& changed) {
    for (std::string& line : body) {
        std::string k;
        if (!lineKey(line, k)) continue;
        if (k != key) continue;

        if (line != desired) {
            line = desired;
            changed = true;
        }
        return;
    }

    // Not there yet: put it where the game's own serialiser would have (these
    // files are written in alphabetical key order).
    std::size_t at = body.size();
    for (std::size_t i = 0; i < body.size(); ++i) {
        std::string k;
        if (!lineKey(body[i], k)) continue;
        if (k > key) { at = i; break; }
    }
    body.insert(body.begin() + at, desired);
    changed = true;
}

static bool hasKey(const std::vector<std::string>& body, const std::string& key) {
    for (const auto& line : body) {
        std::string k;
        if (lineKey(line, k) && k == key) return true;
    }
    return false;
}

void editSection(std::vector<std::string>& body, const SectionRule& rule, bool resetSpeed, bool& changed) {
    // Additive-only: never touch any existing key the game ships with. We only
    // ensure our own Speed keys exist. (The active-camera detection no longer
    // depends on writing Tag coordinates into the Target Player element.)
    // Seed the enable flag only when it is missing, so a manual "= false"
    // (speedometer off for that camera) survives later setup runs.
    if (!hasKey(body, kSpeedEnableKey))
        setKey(body, kSpeedEnableKey,
               std::string(kIndent) + "'" + kSpeedEnableKey + "' = true;", changed);
    // Speed X/Y are seeded only (when missing, or when a reset is requested) so
    // manual tuning in the .params file survives later setup runs.
    if (resetSpeed || !hasKey(body, kSpeedXKey))
        setKey(body, kSpeedXKey,
               std::string(kIndent) + "'" + kSpeedXKey + "' = " + rule.spX + " (0.0, 1.0);", changed);
    if (resetSpeed || !hasKey(body, kSpeedYKey))
        setKey(body, kSpeedYKey,
               std::string(kIndent) + "'" + kSpeedYKey + "' = " + rule.spY + " (0.0, 1.0);", changed);
}

// Splits the text into lines. `eol` becomes the line ending the text already
// uses (CRLF when it has no line break at all), so a LF-only file stays LF-only.
void bytesToLines(const std::vector<std::uint8_t>& data, std::vector<std::string>& lines,
                  const char*& eol) {
    lines.clear();
    eol = "\r\n";
    for (std::size_t k = 0; k < data.size(); ++k) {
        if (data[k] == '\n') {
            if (k == 0 || data[k - 1] != '\r') eol = "\n";
            break;
        }
    }
    std::string line;
    for (const std::uint8_t c : data) {
        if (c == '\n') {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            line.clear();
        } else {
            line.push_back(static_cast<char>(c));
        }
    }
    if (!line.empty()) {
        if (line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
}

void linesToBytes(const std::vector<std::string>& lines, const char* eol,
                  std::vector<std::uint8_t>& data) {
    data.clear();
    for (const std::string& line : lines) {
        data.insert(data.end(), line.begin(), line.end());
        for (const char* c = eol; *c; ++c) data.push_back(static_cast<std::uint8_t>(*c));
    }
}

enum class EditResult { Updated, Unchanged, Skipped, Failed };

EditResult editParamsText(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst) {
    std::vector<std::string> lines;
    const char* eol = "\r\n";
    bytesToLines(src, lines, eol);

    // A mode that has none of our camera sections must not get keys invented
    // for it - there is nowhere to put them.
    bool knowsElement = false;
    for (const std::string& line : lines) {
        if (FindRuleByHeader(line)) { knowsElement = true; break; }
    }
    if (!knowsElement) return EditResult::Skipped;

    std::vector<std::string> out;
    bool changed = false;

    std::size_t i = 0;
    while (i < lines.size()) {
        if (!isSectionHeader(lines[i])) {
            out.push_back(lines[i]);
            ++i;
            continue;
        }

        std::size_t end = i + 1;
        while (end < lines.size() && !isSectionHeader(lines[end])) ++end;

        out.push_back(lines[i]);

        const SectionRule* rule = FindRuleByHeader(lines[i]);
        if (rule) {
            std::vector<std::string> body(lines.begin() + i + 1, lines.begin() + end);
            bool sectionChanged = false;
            editSection(body, *rule, false, sectionChanged);
            changed = changed || sectionChanged;
            out.insert(out.end(), body.begin(), body.end());
        } else {
            out.insert(out.end(), lines.begin() + i + 1, lines.begin() + end);
        }

        i = end;
    }

    if (!changed) return EditResult::Unchanged;
    linesToBytes(out, eol, dst);
    return EditResult::Updated;
}

// ---------------------------------------------------------
// WHAT WE PUSH INTO THE ARCHIVE
// ---------------------------------------------------------
// One section per camera, and these are the files the game picks from per
// mode. Paths are exactly what the archive stores (no prefix).
const char* kParamsPaths[] = {
    "GameModeHUDs/Demolition.params",
    "GameModeHUDs/Elimination.params",
    "GameModeHUDs/HelicopterRevenge.params",
    "GameModeHUDs/HelicopterSurvival.params",
    "GameModeHUDs/KingOfTheAir.params",
    "GameModeHUDs/Nemesis.params",
    "GameModeHUDs/NemesisMulti.params",
    "GameModeHUDs/NemesisRace.params",
    "GameModeHUDs/NemesisSplitScreen.params",
    "GameModeHUDs/QuickRace.params",
    "GameModeHUDs/TimeTrial.params",
    "GameModeHUDs/TimeTrialPlus.params",
    "GameModeHUDs/Tutorial.params",
};

const char* kGfxPath = "UI/HUD/DialsInfo.gfx";

// ---------------------------------------------------------
// EMBEDDED PAYLOADS
// ---------------------------------------------------------
bool loadResource(int id, std::vector<std::uint8_t>& out) {
    const HRSRC res = FindResourceA(nullptr, MAKEINTRESOURCEA(id), LPCSTR(RT_RCDATA));
    if (!res) return false;

    const DWORD size = SizeofResource(nullptr, res);
    const HGLOBAL handle = LoadResource(nullptr, res);
    if (!handle || size == 0) return false;

    const void* locked = LockResource(handle);
    if (!locked) return false;

    const auto* bytes = static_cast<const std::uint8_t*>(locked);
    out.assign(bytes, bytes + size);
    return true;
}

const std::vector<std::uint8_t>& embeddedGfx() {
    static std::vector<std::uint8_t> data;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        loadResource(IDR_DIALSINFO_GFX, data);
    }
    return data;
}

// The archive's own path list, used only to explain a miss.
const std::vector<std::string>& pathList() {
    static std::vector<std::string> lines;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;

        std::vector<std::uint8_t> raw;
        if (loadResource(IDR_ARK_PATHS, raw)) {
            std::string line;
            for (const std::uint8_t c : raw) {
                if (c == '\n') {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (!line.empty()) lines.push_back(line);
                    line.clear();
                } else {
                    line.push_back(static_cast<char>(c));
                }
            }
            if (!line.empty()) lines.push_back(line);
        }
    }
    return lines;
}

// "game mode huds/quickrace.params" is not in the archive - is the same file
// stored under another prefix? The list is what answers that.
std::string nearMiss(const std::string& wanted) {
    const std::string wantName = fileName(wanted);

    std::string hint;
    int shown = 0;
    for (const std::string& candidate : pathList()) {
        if (candidate.size() != wanted.size()) continue;
        if (_stricmp(candidate.c_str(), wanted.c_str()) == 0) continue;
        if (_stricmp(fileName(candidate).c_str(), wantName.c_str()) != 0) continue;

        if (!hint.empty()) hint += ", ";
        hint += candidate;
        if (++shown == 2) break;
    }
    return hint;
}

// ---------------------------------------------------------
// UNDO FILE
// ---------------------------------------------------------
struct UndoRow {
    std::uint32_t index;
    Entry original;
};

bool undoPath(const std::string& arkPath, std::string& out) {
    out = arkPath + ".speedo-undo";
    return true;
}

// Undo file layout: "USD1", u64 original archive size, u32 row count, then per
// row a u32 table index followed by the first 16 bytes of the original row.
bool readUndoFile(const std::string& path, std::uint64_t& originalSize,
                  std::vector<UndoRow>& rows, std::string& error) {
    rows.clear();
    std::vector<std::uint8_t> bytes;
    if (!wpath::ReadAll(path, bytes)) {
        error = "no undo file next to the archive";
        return false;
    }
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "USD1", 4) != 0) {
        error = "the undo file is not readable";
        return false;
    }
    std::uint32_t count = 0;
    std::memcpy(&originalSize, bytes.data() + 4, 8);
    std::memcpy(&count, bytes.data() + 12, 4);
    if (bytes.size() != 16ull + 20ull * count) {
        error = "the undo file is truncated";
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        UndoRow row = {};
        const std::uint8_t* at = bytes.data() + 16 + 20ull * i;
        std::memcpy(&row.index, at, 4);
        std::memcpy(static_cast<void*>(&row.original), at + 4, 16);
        rows.push_back(row);
    }
    return true;
}

bool writeUndoFile(const std::string& path, std::uint64_t originalSize,
                   const std::vector<UndoRow>& rows, std::string& error) {
    std::vector<std::uint8_t> bytes;
    bytes.insert(bytes.end(), { 'U', 'S', 'D', '1' });
    const std::uint32_t count = static_cast<std::uint32_t>(rows.size());
    const auto* size = reinterpret_cast<const std::uint8_t*>(&originalSize);
    bytes.insert(bytes.end(), size, size + 8);
    const auto* cnt = reinterpret_cast<const std::uint8_t*>(&count);
    bytes.insert(bytes.end(), cnt, cnt + 4);
    for (const UndoRow& row : rows) {
        const auto* idx = reinterpret_cast<const std::uint8_t*>(&row.index);
        bytes.insert(bytes.end(), idx, idx + 4);
        const auto* orig = reinterpret_cast<const std::uint8_t*>(&row.original);
        bytes.insert(bytes.end(), orig, orig + 16);
    }
    std::string writeError;
    if (!wpath::WriteAtomic(path, bytes.data(), bytes.size(), writeError)) {
        error = "cannot write " + fileName(path) + ": " + writeError;
        return false;
    }
    return true;
}

// Records the original rows of the entries about to be rewritten. An undo file
// from an earlier run that still describes this archive is MERGED, so going
// back always reaches the very first original state; a stale one (the archive
// was replaced or restored since) is kept aside as .old instead of being lost.
bool writeUndo(const Archive& archive, const std::vector<UndoRow>& newRows, std::string& error) {
    std::string path;
    undoPath(archive.path(), path);

    std::uint64_t originalSize = archive.fileSize();
    std::vector<UndoRow> rows = newRows;

    if (wpath::Exists(path)) {
        std::uint64_t oldSize = 0;
        std::vector<UndoRow> oldRows;
        std::string ignored;
        bool stillValid = readUndoFile(path, oldSize, oldRows, ignored) &&
                          archive.fileSize() >= oldSize && !oldRows.empty();
        for (const UndoRow& row : oldRows) {
            if (row.index >= archive.entryCount() ||
                archive.entryAt(row.index).offset < oldSize) {  // row not patched any more
                stillValid = false;
                break;
            }
        }

        if (stillValid) {
            originalSize = oldSize;
            rows = oldRows;
            for (const UndoRow& add : newRows) {
                bool known = false;
                for (const UndoRow& have : oldRows)
                    if (have.index == add.index) { known = true; break; }
                if (!known) rows.push_back(add);
            }
        } else {
            MoveFileExW(wpath::Widen(path).c_str(), wpath::Widen(path + ".old").c_str(),
                        MOVEFILE_REPLACE_EXISTING);
        }
    }
    return writeUndoFile(path, originalSize, rows, error);
}

}  // namespace

// ---------------------------------------------------------
// ARCHIVE
// ---------------------------------------------------------
Archive::~Archive() {
    close();
}

void Archive::close() {
    if (handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
    entries_.clear();
    path_.clear();
    fileSize_ = 0;
    rawCount_ = 0;
    compressedCount_ = 0;
}

bool Archive::seek(std::uint64_t offset, std::string& error) {
    LARGE_INTEGER li;
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(handle_, li, nullptr, FILE_BEGIN)) {
        error = "seek failed";
        return false;
    }
    return true;
}

bool Archive::open(const std::string& path, std::string& error, bool writable) {
    close();
    writable_ = writable;

    // Read-only opens share with writers, so analysing never fails just because
    // the game is running; a writable open is exclusive against other writers.
    handle_ = CreateFileW(wpath::Widen(path).c_str(),
                          writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                          writable ? FILE_SHARE_READ : (FILE_SHARE_READ | FILE_SHARE_WRITE),
                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION)
            error = "the archive is in use by another program - close the game and try again";
        else if (code == ERROR_ACCESS_DENIED)
            error = "access denied - check that the file is not read-only or protected "
                    "(try running the tool as administrator)";
        else if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
            error = "the archive was not found";
        else
            error = "cannot open the archive (error " + std::to_string(code) + ")";
        return false;
    }

    LARGE_INTEGER size;
    if (!GetFileSizeEx(handle_, &size)) {
        error = "cannot read the file size";
        return false;
    }
    fileSize_ = static_cast<std::uint64_t>(size.QuadPart);
    path_ = path;

    Header header = {};
    if (!seek(0, error)) return false;
    DWORD got = 0;
    if (!ReadFile(handle_, &header, sizeof(header), &got, nullptr) || got != sizeof(header)) {
        error = "cannot read the ark header";
        return false;
    }

    if (header.magic != 0x00010000u) {
        error = "not a pc ark (bad magic)";
        return false;
    }
    if (header.strCount != 0 || header.strOffset != header.hdrLen) {
        error = "unexpected ark header";
        return false;
    }
    if (header.count == 0 || header.count > 1000000u) {
        error = "bad entry count";
        return false;
    }

    const std::uint64_t tableEnd = 24ull + 20ull * header.count;
    if (tableEnd > fileSize_) {
        error = "entry table exceeds the file size";
        return false;
    }

    entries_.resize(header.count);
    if (!seek(24, error)) return false;
    if (!ReadFile(handle_, entries_.data(), static_cast<DWORD>(20ull * header.count), &got, nullptr) ||
        got != 20ull * header.count) {
        error = "cannot read the entry table";
        return false;
    }

    for (const Entry& entry : entries_) {
        if (entry.ctype == 0) {
            ++rawCount_;
        } else if (entry.ctype == 1) {
            ++compressedCount_;
        } else {
            error = "unknown compression type in the entry table";
            return false;
        }
        if (static_cast<std::uint64_t>(entry.offset) + entry.len > fileSize_) {
            error = "an entry points outside the file";
            return false;
        }
    }

    sortedByHash_ = std::is_sorted(entries_.begin(), entries_.end(),
                                   [](const Entry& a, const Entry& b) { return a.hash < b.hash; });
    return true;
}

int Archive::findEntry(std::uint32_t hash) const {
    if (sortedByHash_) {
        const auto it = std::lower_bound(entries_.begin(), entries_.end(), hash,
                                         [](const Entry& e, std::uint32_t v) { return e.hash < v; });
        if (it != entries_.end() && it->hash == hash)
            return static_cast<int>(it - entries_.begin());
        return -1;
    }

    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].hash == hash) return static_cast<int>(i);
    return -1;
}

bool Archive::readEntry(std::size_t index, std::vector<std::uint8_t>& out, std::string& error) {
    if (index >= entries_.size()) {
        error = "entry index out of range";
        return false;
    }
    const Entry& entry = entries_[index];

    std::vector<std::uint8_t> stored(entry.len);
    if (!seek(entry.offset, error)) return false;

    DWORD got = 0;
    if (!ReadFile(handle_, stored.data(), entry.len, &got, nullptr) || got != entry.len) {
        error = "cannot read the entry";
        return false;
    }

    if (entry.ctype == 0) {
        out = std::move(stored);
        return true;
    }
    if (!lzssDecompress(stored, out, entry.rawLen)) {
        error = "lzss decompress failed";
        return false;
    }
    return true;
}

bool Archive::writeAt(std::uint64_t offset, const void* data, std::uint32_t size, std::string& error) {
    if (!writable_) {
        error = "the archive was opened read-only";
        return false;
    }
    if (!seek(offset, error)) return false;

    DWORD put = 0;
    if (!WriteFile(handle_, data, size, &put, nullptr) || put != size) {
        error = "write failed";
        return false;
    }
    return true;
}

bool Archive::truncate(std::uint64_t size, std::string& error) {
    if (!writable_) {
        error = "the archive was opened read-only";
        return false;
    }
    if (!seek(size, error)) return false;
    if (!SetEndOfFile(handle_)) {
        error = "cannot truncate the archive";
        return false;
    }
    fileSize_ = size;
    return true;
}

bool Archive::flush() {
    return FlushFileBuffers(handle_) != 0;
}

// ---------------------------------------------------------
// LOCATING THE ARCHIVE
// ---------------------------------------------------------
// Search is strictly downward: the tool sits next to the game's exe (or inside
// its folder), so only the start folder, its data\ subfolder, and one level of
// subfolders are checked. Walking up to parent folders would pick up some
// other game install on the same drive - that is never what the user wants.
bool findResidentArk(const std::string& start, std::string& found) {
    std::vector<std::string> candidates;

    candidates.push_back(start + "\\Resident.ark");
    candidates.push_back(start + "\\data\\Resident.ark");

    // The tool may sit one folder above the game's own directory.
    std::vector<wpath::DirEntry> entries;
    if (wpath::ListDir(start, "*", entries)) {
        for (const wpath::DirEntry& e : entries)
            if (e.isDir) candidates.push_back(start + "\\" + e.name + "\\data\\Resident.ark");
    }

    for (const std::string& candidate : candidates) {
        if (fileExists(candidate)) {
            found = candidate;
            return true;
        }
    }
    return false;
}

bool looksLikeArk(const std::string& path, std::string& error) {
    Archive archive;
    return archive.open(path, error, false);  // read-only: just look
}

// ---------------------------------------------------------
// ANALYSIS
// ---------------------------------------------------------
void analyze(Archive& archive, std::vector<Item>& items) {
    for (Item& item : items) {
        item.indices.clear();
        item.data.clear();
        item.report = Report{};
        item.enabled = true;

        std::string error;

        if (item.target == Target::Params) {
            const int total = static_cast<int>(sizeof(kParamsPaths) / sizeof(kParamsPaths[0]));
            std::string missing;
            std::string unreadable;
            int found = 0;
            int pending = 0;

            for (const char* path : kParamsPaths) {
                const int index = archive.findEntry(pathHash(path));
                if (index < 0) {
                    if (missing.empty()) missing = path;
                    continue;
                }
                ++found;

                std::vector<std::uint8_t> src;
                if (!archive.readEntry(static_cast<std::size_t>(index), src, error)) {
                    if (unreadable.empty()) unreadable = path;
                    continue;
                }

                std::vector<std::uint8_t> dst;
                switch (editParamsText(src, dst)) {
                case EditResult::Updated:
                    item.indices.push_back(static_cast<std::size_t>(index));
                    item.data.push_back(std::move(dst));
                    ++pending;
                    break;
                case EditResult::Unchanged:
                case EditResult::Skipped:
                    break;
                case EditResult::Failed:
                    if (unreadable.empty()) unreadable = path;
                    break;
                }
            }

            item.report.total = total;
            item.report.found = found;
            item.report.pending = pending;

            char text[256];
            if (found == 0) {
                item.report.state = State::Mismatch;
                item.report.detail = "no GameModeHUDs entries - not the retail/steam archive?";
            } else if (!unreadable.empty()) {
                item.report.state = State::Mismatch;
                std::snprintf(text, sizeof(text), "cannot read %s", unreadable.c_str());
                item.report.detail = text;
            } else {
                // Entries the archive does not have are not an error: every
                // mode file is independent, so the ones present are still patched.
                std::snprintf(text, sizeof(text), "%d/%d parameter files verified%s", found, total,
                              pending ? "" : " - all correct");
                item.report.detail = text;
                if (found < total) {
                    item.report.detail += " (" + std::to_string(total - found) +
                                          " not in this archive, e.g. " + missing + ")";
                }
                if (pending) {
                    std::snprintf(text, sizeof(text), ", %d will change", pending);
                    item.report.detail += text;
                    item.report.state = State::Patchable;
                } else {
                    item.report.state = State::AlreadyPatched;
                }
            }
            continue;
        }

        // DialsInfo.gfx
        const std::vector<std::uint8_t>& gfx = embeddedGfx();
        item.report.total = 1;

        if (gfx.empty()) {
            item.report.state = State::Mismatch;
            item.report.detail = "the embedded movie is missing";
            continue;
        }

        const int index = archive.findEntry(pathHash(kGfxPath));
        if (index < 0) {
            item.report.state = State::Mismatch;
            std::string text = "missing ";
            text += kGfxPath;
            const std::string hint = nearMiss(kGfxPath);
            if (!hint.empty()) text += " - stored as " + hint + "?";
            item.report.detail = text;
            continue;
        }

        item.report.found = 1;

        std::vector<std::uint8_t> current;
        if (!archive.readEntry(static_cast<std::size_t>(index), current, error)) {
            item.report.state = State::Mismatch;
            item.report.detail = "cannot read " + std::string(kGfxPath);
            continue;
        }

        // Already correct when the movie already carries everything this mod
        // version calls into. (The embedded resource is the pristine original,
        // so matching its bytes means "unpatched", not "already correct".)
        const gfxinject::Sig sig = gfxinject::Classify(current);
        if (sig == gfxinject::Sig::Current) {
            item.report.state = State::AlreadyPatched;
            item.report.detail = "already correct";
        } else if (sig == gfxinject::Sig::Outdated) {
            // Stacking a second copy on an older speedometer would break the
            // movie, and the archive holds no clean copy to re-inject into.
            item.report.state = State::Mismatch;
            item.report.detail = "an older speedometer is installed - restore the original "
                                 "(undo) first, then run the setup again";
        } else {
            // Prefer injecting into whatever bytes are in the archive.
            std::vector<std::uint8_t> injected;
            std::string injError;
            if (gfxinject::Inject(current, injected, injError)) {
                item.report.detail = "will be injected";
                item.data.push_back(injected);
            } else {
                // Not injectable: do not overwrite the entry with a full copy.
                item.report.state = State::Mismatch;
                item.report.detail = "cannot patch this movie (" + injError + ")";
                continue;
            }
            item.report.state = State::Patchable;
            item.report.pending = 1;
            item.indices.push_back(static_cast<std::size_t>(index));
        }
    }
}

// ---------------------------------------------------------
// APPLYING
// ---------------------------------------------------------
bool apply(Archive& archive, std::vector<Item>& items, bool fullBackup,
           std::string& message, std::string& error) {
    struct Staged {
        std::size_t index;
        const std::vector<std::uint8_t>* data;
    };

    std::vector<Staged> staged;
    int changedParams = 0;
    int changedFiles = 0;

    for (const Item& item : items) {
        if (!item.mandatory && !item.enabled) continue;

        // Never write from an item the analysis flagged as not matching.
        if (item.report.state == State::Mismatch) {
            if (item.mandatory) {
                error = std::string(item.label) + ": " + item.report.detail;
                return false;
            }
            continue;
        }

        for (std::size_t k = 0; k < item.indices.size(); ++k) {
            for (const Staged& already : staged) {
                if (already.index == item.indices[k]) {
                    error = "internal: the same entry was staged twice";
                    return false;
                }
            }
            staged.push_back({ item.indices[k], &item.data[k] });
            if (item.target == Target::Params) ++changedParams; else ++changedFiles;
        }
    }

    if (staged.empty()) {
        message = "Nothing to do - everything is already correct.";
        return true;
    }

    // The original rows, so the archive can be put back without a full copy.
    std::vector<UndoRow> originalRows;
    for (const Staged& entry : staged)
        originalRows.push_back({ static_cast<std::uint32_t>(entry.index), archive.entryAt(entry.index) });

    if (!writeUndo(archive, originalRows, error))
        return false;

    if (fullBackup) {
        const std::string backup = archive.path() + ".speedo-bak";
        if (!wpath::Exists(backup)) {
            if (!wpath::CopyNoOverwrite(archive.path(), backup)) {
                error = "cannot write " + fileName(backup);
                return false;
            }
        }
    }

    // The data first: if anything goes wrong here the old table still points at
    // the old bytes, so the archive stays valid. The table rows are the last
    // thing to change.
    std::uint64_t at = archive.fileSize();
    std::vector<std::uint64_t> offsets(staged.size());

    for (std::size_t i = 0; i < staged.size(); ++i) {
        const std::vector<std::uint8_t>& data = *staged[i].data;
        // Table offsets and lengths are 32-bit.
        if (data.size() > 0xFFFFFFFFull || at + data.size() > 0xFFFFFFFFull) {
            error = "the archive cannot grow any further (32-bit offsets); nothing was changed";
            return false;
        }
        if (!archive.writeAt(at, data.data(), static_cast<std::uint32_t>(data.size()), error))
            return false;

        offsets[i] = at;
        at += data.size();
    }

    // Make sure the new bytes are on disk before any table row points at them.
    if (!archive.flush()) {
        error = "cannot flush the new data to disk; the archive table was not changed";
        return false;
    }

    for (std::size_t i = 0; i < staged.size(); ++i) {
        Entry row = archive.entryAt(staged[i].index);
        row.ctype = 0;  // stored plainly: the game accepts either per entry
        row.offset = static_cast<std::uint32_t>(offsets[i]);
        row.len = static_cast<std::uint32_t>(staged[i].data->size());
        row.rawLen = row.len;

        // Only the first sixteen bytes change - the hash stays where it is.
        if (!archive.writeAt(24 + 20ull * staged[i].index, &row, 16, error))
            return false;
    }

    archive.flush();

    char text[256];
    std::snprintf(text, sizeof(text), "Success: %d parameter file%s%s updated in %s",
                  changedParams, changedParams == 1 ? "" : "s",
                  changedFiles ? " and DialsInfo.gfx" : "", fileName(archive.path()).c_str());
    message = text;
    return true;
}

bool restoreFromUndo(const std::string& arkPath, std::string& message, std::string& error) {
    std::string path;
    undoPath(arkPath, path);

    std::uint64_t originalSize = 0;
    std::vector<UndoRow> rows;
    if (!readUndoFile(path, originalSize, rows, error)) return false;

    Archive archive;
    if (!archive.open(arkPath, error, true)) return false;

    // The undo file only fits the archive it was written for: the archive must
    // not be shorter than it was, and every recorded row must currently point
    // at data we appended (past the original end of the file).
    if (archive.fileSize() < originalSize) {
        error = "the undo file does not belong to this archive (the archive is smaller)";
        return false;
    }
    int patched = 0;
    for (const UndoRow& row : rows) {
        if (row.index >= archive.entryCount()) {
            error = "the undo file does not belong to this archive";
            return false;
        }
        if (archive.entryAt(row.index).offset >= originalSize) ++patched;
    }
    if (patched == 0) {
        message = fileName(arkPath) + " is already in its original state.";
        return true;
    }
    if (patched != static_cast<int>(rows.size())) {
        error = "the undo file only partly matches this archive; it was changed after the "
                "setup ran, so nothing was restored";
        return false;
    }

    for (const UndoRow& row : rows) {
        if (!archive.writeAt(24 + 20ull * row.index, &row.original, 16, error)) return false;
    }
    if (!archive.flush()) {
        error = "cannot flush the restored table to disk";
        return false;
    }
    if (!archive.truncate(originalSize, error)) return false;

    message = "Restored " + fileName(arkPath) + " from its undo file.";
    return true;
}

}  // namespace ark
