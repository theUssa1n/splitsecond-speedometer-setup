#pragma once

#include <string>

// ---------------------------------------------------------
// CAMERA-SECTION RULES (shared by dc_params.cpp and ark.cpp)
// ---------------------------------------------------------
// Each camera section has its own speed position:
//
//   speed (Speed Element X/Y) - the actual position of our speedometer clip.
//   These are written once as a seed (only when the key is missing) so that
//   manual tuning in the .params file survives later setup runs.
//
// The setup is additive-only: it never modifies any key the game already ships
// with. Speed seeds are initial values that the user tunes per camera.
struct SectionRule {
    const char* name;   // section leaf, e.g. "Splitscreen Horizontal"
    const char* spX;    // Speed Element X (seed)
    const char* spY;    // Speed Element Y (seed)
};

const SectionRule kRules[] = {
    { "Bumper",                 "-0.650", "0.815" },
    { "Chase",                  "-0.350", "0.285" },
    { "Splitscreen Horizontal", "-0.580", "0.955" },
    { "Splitscreen Vertical",   "-0.330", "0.725" },
};

// Returns the rule for a section header line, but only when the header is
// exactly "/RaceSetupHUD/<rule name>:" (trailing blanks allowed). Sections
// with the same leaf under a different root are deliberately NOT matched, so
// the setup edits exactly the sections the mod reads.
inline const SectionRule* FindRuleByHeader(const std::string& line) {
    static const char kPrefix[] = "/RaceSetupHUD/";
    const std::size_t prefixLen = sizeof(kPrefix) - 1;
    if (line.compare(0, prefixLen, kPrefix) != 0) return nullptr;

    const std::size_t end = line.find_last_not_of(" \t\r\n");
    if (end == std::string::npos || line[end] != ':' || end <= prefixLen) return nullptr;

    const std::string leaf = line.substr(prefixLen, end - prefixLen);
    for (const SectionRule& rule : kRules)
        if (leaf == rule.name) return &rule;
    return nullptr;
}
