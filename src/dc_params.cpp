// ---------------------------------------------------------
// DC (UNPACKED) PARAMETER EDITING
//
// The retail / dc build keeps the hud parameters as loose
// .params files under Deferred\GameModeHUDs (or Data\GameModeHUDs
// on some layouts). This module rewrites the Target Player Element
// placement in every mode file, keeping a .bak of each file it
// touches. Running it twice is harmless.
// ---------------------------------------------------------
#include "dc_params.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "gfx_inject.h"
#include "resource.h"
#include "speed_rules.h"
#include "wpath.h"

namespace dc {

namespace {

// ---------------------------------------------------------
// THE VALUES
// ---------------------------------------------------------
// The camera-section rules (Target tag + Speed seed) live in the shared
// speed_rules.h so dc_params.cpp and ark.cpp can never drift apart.
// Bonnet keeps whatever the game shipped with, so it has no rule.

// Additive-only setup: we never modify any key the game already ships with. The
// game's own element values (Target Player X/Y, Enable flags, ...) are left
// exactly as-is. We only add / ensure our OWN Speed keys exist.
const char* kSpeedEnableKey  = "Enable Speed Element";
const char* kSpeedXKey       = "Speed Element X";
const char* kSpeedYKey       = "Speed Element Y";

const char* kIndent = "\t";

// ---------------------------------------------------------
// SMALL HELPERS
// ---------------------------------------------------------
std::string ParentDir(const std::string& p) {
    const size_t slash = p.find_last_of("\\/");
    if (slash == std::string::npos) return std::string();
    if (slash == 2 && p.size() > 1 && p[1] == ':') return p.substr(0, 3);  // "D:\"
    if (slash == 0) return std::string();
    return p.substr(0, slash);
}

// Any "/Something/Leaf:" line starts a new section (whatever its root).
bool IsSectionHeader(const std::string& line) {
    if (line.empty() || line[0] != '/') return false;
    const size_t end = line.find_last_not_of(" \t\r\n");
    return end != std::string::npos && line[end] == ':';
}

// "'Some Key' = 1.0 (0.0, 1.0);"  ->  "Some Key"
bool LineKey(const std::string& line, std::string& key) {
    const size_t open = line.find('\'');
    if (open == std::string::npos) return false;

    const size_t close = line.find('\'', open + 1);
    if (close == std::string::npos) return false;

    if (line.find('=', close + 1) == std::string::npos) return false;

    key = line.substr(open + 1, close - open - 1);
    return true;
}

// ---------------------------------------------------------
// EDITING ONE SECTION
// ---------------------------------------------------------
void SetKey(std::vector<std::string>& body, const std::string& key,
            const std::string& desired, bool& changed) {
    for (std::string& line : body) {
        std::string k;
        if (!LineKey(line, k)) continue;
        if (k != key) continue;

        if (line != desired) {
            line = desired;
            changed = true;
        }
        return;
    }

    // Not there yet: insert it where the game's own serialiser would have put
    // it (these files are written in alphabetical key order).
    size_t at = body.size();
    for (size_t i = 0; i < body.size(); ++i) {
        std::string k;
        if (!LineKey(body[i], k)) continue;
        if (k > key) { at = i; break; }
    }
    body.insert(body.begin() + at, desired);
    changed = true;
}

bool HasKey(const std::vector<std::string>& body, const std::string& key) {
    for (const auto& line : body) {
        std::string k;
        if (LineKey(line, k) && k == key) return true;
    }
    return false;
}

void EditSection(std::vector<std::string>& body, const SectionRule& rule, bool resetSpeed, bool& changed) {
    // Additive-only: never touch any existing key the game ships with. We only
    // ensure our own Speed keys exist. (The active-camera detection no longer
    // depends on writing Tag coordinates into the Target Player element.)
    // Seed the enable flag only when it is missing, so a manual "= false"
    // (speedometer off for that camera) survives later setup runs.
    if (!HasKey(body, kSpeedEnableKey))
        SetKey(body, kSpeedEnableKey,
               std::string(kIndent) + "'" + kSpeedEnableKey + "' = true;", changed);
    // Speed X/Y are seeded only (when missing, or when a reset is requested) so
    // manual tuning in the .params file survives later setup runs.
    if (resetSpeed || !HasKey(body, kSpeedXKey))
        SetKey(body, kSpeedXKey,
               std::string(kIndent) + "'" + kSpeedXKey + "' = " + rule.spX + " (0.0, 1.0);", changed);
    if (resetSpeed || !HasKey(body, kSpeedYKey))
        SetKey(body, kSpeedYKey,
               std::string(kIndent) + "'" + kSpeedYKey + "' = " + rule.spY + " (0.0, 1.0);", changed);
}

// ---------------------------------------------------------
// FILE HANDLING
// ---------------------------------------------------------
// Splits the file into lines. `eol` is the line ending the file already uses
// (so a LF-only file stays LF-only); CRLF is the default for a file without
// any line break.
std::vector<std::string> ReadLines(const std::string& path, bool& ok, const char*& eol) {
    std::vector<std::string> lines;
    eol = "\r\n";

    std::vector<std::uint8_t> bytes;
    ok = wpath::ReadAll(path, bytes);
    if (!ok) return lines;

    const std::string text(bytes.begin(), bytes.end());
    const size_t lf = text.find('\n');
    if (lf != std::string::npos && (lf == 0 || text[lf - 1] != '\r')) eol = "\n";

    std::string line;
    for (char c : text) {
        if (c == '\n') {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            line.clear();
        } else {
            line.push_back(c);
        }
    }
    if (!line.empty()) {  // file without a trailing newline
        if (line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

bool WriteLines(const std::string& path, const std::vector<std::string>& lines,
                const char* eol, std::string& error) {
    std::string text;
    for (const std::string& line : lines) {
        text += line;
        text += eol;
    }
    return wpath::WriteAtomic(path, text.data(), text.size(), error);
}

// The original is kept once; a second run never overwrites a good backup.
bool BackupOnce(const std::string& path) {
    const std::string backup = path + ".bak";
    if (wpath::Exists(backup)) return true;
    return wpath::CopyNoOverwrite(path, backup);
}

// ---------------------------------------------------------
// ONE .params FILE
// ---------------------------------------------------------
enum class FileResult { Skipped, Unchanged, Updated, Failed };

FileResult ProcessFile(const std::string& path, bool& changedAny, std::string& error) {
    bool ok = false;
    const char* eol = "\r\n";
    const std::vector<std::string> lines = ReadLines(path, ok, eol);
    if (!ok) {
        error = "cannot read";
        return FileResult::Failed;
    }

    // A mode that has none of our camera sections (HelicopterMulti, for
    // instance) is not editable - there is nowhere to put the keys.
    bool knowsElement = false;
    for (const std::string& line : lines) {
        if (FindRuleByHeader(line)) { knowsElement = true; break; }
    }
    if (!knowsElement) return FileResult::Skipped;

    std::vector<std::string> out;
    bool changed = false;

    size_t i = 0;
    while (i < lines.size()) {
        if (!IsSectionHeader(lines[i])) {
            out.push_back(lines[i]);
            ++i;
            continue;
        }

        // Collect the whole section: the header plus every line up to the next
        // one.
        size_t end = i + 1;
        while (end < lines.size() && !IsSectionHeader(lines[end])) ++end;

        out.push_back(lines[i]);

        const SectionRule* rule = FindRuleByHeader(lines[i]);
        if (rule) {
            std::vector<std::string> body(lines.begin() + i + 1, lines.begin() + end);

            bool sectionChanged = false;
            EditSection(body, *rule, false, sectionChanged);

            if (sectionChanged) {
                changed = true;
                changedAny = true;
            }
            out.insert(out.end(), body.begin(), body.end());
        } else {
            out.insert(out.end(), lines.begin() + i + 1, lines.begin() + end);
        }

        i = end;
    }

    if (!changed) return FileResult::Unchanged;

    if (!BackupOnce(path)) {
        error = "cannot write backup";
        return FileResult::Failed;
    }
    std::string writeError;
    if (!WriteLines(path, out, eol, writeError)) {
        error = writeError;
        return FileResult::Failed;
    }
    return FileResult::Updated;
}

// ---------------------------------------------------------
// LOCATING THE GAME
// ---------------------------------------------------------
// The hud parameters live under a different root depending on the build: the
// retail exe reads Deferred\GameModeHUDs, the steam / xenon exe Data\GameModeHUDs.
void AddCandidates(std::vector<std::string>& out, const std::string& dir) {
    out.push_back(dir + "\\Deferred\\GameModeHUDs");
    out.push_back(dir + "\\Data\\GameModeHUDs");
}

bool FindHudDir(const std::string& start, std::string& found) {
    std::vector<std::string> candidates;

    std::string dir = start;
    for (int level = 0; level < 4 && !dir.empty(); ++level) {
        AddCandidates(candidates, dir);

        // The exe may sit one folder above the game's own directory.
        std::vector<wpath::DirEntry> entries;
        if (wpath::ListDir(dir, "*", entries)) {
            for (const wpath::DirEntry& e : entries)
                if (e.isDir) AddCandidates(candidates, dir + "\\" + e.name);
        }

        const std::string parent = ParentDir(dir);
        if (parent.empty() || parent == dir) break;
        dir = parent;
    }

    for (const std::string& candidate : candidates) {
        if (wpath::IsDir(candidate)) {
            found = candidate;
            return true;
        }
    }
    return false;
}

// The embedded movie, from the resource compiler.
bool EmbeddedGfx(std::vector<std::uint8_t>& out) {
    const HRSRC res = FindResourceA(nullptr, MAKEINTRESOURCEA(IDR_DIALSINFO_GFX),
                                    LPCSTR(RT_RCDATA));
    if (!res) return false;
    const HGLOBAL handle = LoadResource(nullptr, res);
    if (!handle) return false;
    const void* data = LockResource(handle);
    const std::size_t size = static_cast<std::size_t>(SizeofResource(nullptr, res));
    if (!data || size == 0) return false;
    out.assign(static_cast<const std::uint8_t*>(data),
               static_cast<const std::uint8_t*>(data) + size);
    return true;
}

}  // namespace

// ---------------------------------------------------------
// PUBLIC API
// ---------------------------------------------------------
bool probe(const std::string& root, std::string& hudDir) {
    return FindHudDir(root, hudDir);
}

bool installGfx(const std::string& root, std::string& error) {
    std::vector<std::uint8_t> embedded;
    if (!EmbeddedGfx(embedded)) {
        error = "embedded DialsInfo.gfx is missing";
        return false;
    }

    // The ui folder is derived from the folder the parameters were found in
    // (<base>\Deferred\GameModeHUDs -> <base>\Deferred\UI\HUD), so both always
    // belong to the same install.
    std::string hudDir;
    if (!FindHudDir(root, hudDir)) {
        error = "Could not find the game folder (Deferred\\GameModeHUDs or Data\\GameModeHUDs).";
        return false;
    }
    const std::string target = ParentDir(hudDir) + "\\UI\\HUD";
    if (!wpath::IsDir(target)) {
        error = "Could not find the ui hud folder next to the parameters (" + target + ").";
        return false;
    }

    const std::string path = target + "\\DialsInfo.gfx";
    const std::string backup = path + ".bak";

    std::vector<std::uint8_t> onDisk;
    wpath::ReadAll(path, onDisk);  // empty when missing / unreadable

    if (!onDisk.empty() && onDisk == embedded) return true;  // exactly our movie

    // Which injection source do we have?
    std::vector<std::uint8_t> source;
    const gfxinject::Sig sig = gfxinject::Classify(onDisk);
    if (sig == gfxinject::Sig::Current) return true;  // already carries everything we call

    if (sig == gfxinject::Sig::Outdated) {
        // A previous (older) mod version patched this file. Re-inject into the
        // clean backup instead of stacking a second copy on top.
        std::vector<std::uint8_t> clean;
        if (wpath::ReadAll(backup, clean) && !clean.empty() &&
            gfxinject::Classify(clean) == gfxinject::Sig::None) {
            source = clean;
        } else {
            error = "DialsInfo.gfx carries an older speedometer and no clean backup was found. "
                    "Restore the original DialsInfo.gfx, then run the setup again.";
            return false;
        }
    } else {
        source = onDisk;

        // The file is clean now. Keep one backup of it; if the existing backup
        // is a different file (the game was updated or re-verified since), keep
        // the old one aside as .bak.prev rather than restoring stale data later.
        if (!onDisk.empty()) {
            std::vector<std::uint8_t> oldBackup;
            const bool haveBackup = wpath::ReadAll(backup, oldBackup);
            if (!haveBackup) {
                if (!wpath::CopyNoOverwrite(path, backup)) {
                    error = "cannot write the backup of DialsInfo.gfx";
                    return false;
                }
            } else if (oldBackup != onDisk) {
                MoveFileExW(wpath::Widen(backup).c_str(), wpath::Widen(backup + ".prev").c_str(),
                            MOVEFILE_REPLACE_EXISTING);
                if (!wpath::CopyNoOverwrite(path, backup)) {
                    error = "cannot write the backup of DialsInfo.gfx";
                    return false;
                }
            }
        }
    }

    // Inject into whatever game file is on disk (works on any pristine copy and
    // leaves every other part untouched).
    std::vector<std::uint8_t> injected;
    std::string injError;
    if (!source.empty() && gfxinject::Inject(source, injected, injError)) {
        std::string writeError;
        if (!wpath::WriteAtomic(path, injected.data(), injected.size(), writeError)) {
            error = "cannot write DialsInfo.gfx: " + writeError;
            return false;
        }
        return true;
    }

    // Not injectable: refuse instead of overwriting the game's movie with a
    // full copy that may belong to another game version.
    error = "DialsInfo.gfx could not be patched (" +
            (injError.empty() ? std::string("file missing or unreadable") : injError) +
            "). Nothing was changed.";
    return false;
}

Result applyParams(const std::string& root) {
    Result result;

    if (!FindHudDir(root, result.hudDir)) {
        result.error = "Could not find the hud parameters "
                       "(Deferred\\GameModeHUDs or Data\\GameModeHUDs).";
        return result;
    }
    result.found = true;

    std::vector<std::string> files;
    std::vector<wpath::DirEntry> entries;
    if (wpath::ListDir(result.hudDir, "*.params", entries)) {
        for (const wpath::DirEntry& e : entries)
            if (!e.isDir) files.push_back(result.hudDir + "\\" + e.name);
    }
    std::sort(files.begin(), files.end());

    for (const std::string& path : files) {
        std::string error;
        bool touched = false;
        switch (ProcessFile(path, touched, error)) {
        case FileResult::Updated:   ++result.updated;   break;
        case FileResult::Unchanged: ++result.unchanged; break;
        case FileResult::Skipped:   ++result.skipped;   break;
        case FileResult::Failed:
            ++result.failed;
            if (result.error.empty()) result.error = error + ": " + path;
            break;
        }
    }
    return result;
}

}  // namespace dc
