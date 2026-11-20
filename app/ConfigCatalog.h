#pragma once

#include <QString>

#include <string>

// What the Config tab knows about each Config name (owner, 2026-11-11): the wording shown, the box it sits in, how it
// is edited and whether it shows only with "Show all configurations". The names stay the engine's (build files keep
// them); only the label is new. A name the table lacks still shows, worded from the name itself.
enum class ConfigGroup { General, Combat, Enemy, Debuffs, Skills, Values };

enum class ConfigKind {
    Flag,      // Off / On
    Count,     // whole steps (stacks, enemies, casts)
    Percent,   // 0-100 %
    Number,    // anything else (seconds, metres, Rating)
};

struct ConfigEntry {
    QString label;
    ConfigGroup group = ConfigGroup::Combat;
    ConfigKind kind = ConfigKind::Flag;
    bool advanced = false;   // a value the engine works out from the build: shown with "Show all configurations"
    double step = 1.0;
    bool known = false;   // in the table (else worded from the name)
    int order = 1 << 20;  // the table's order within a box; names it lacks come after, by label
};

QString configGroupTitle(ConfigGroup group);

// The entry for a Config name; `isFlag` says which kind of read it was (a switch or a value).
ConfigEntry describeConfig(const std::string& name, bool isFlag);

// Names the engine sets itself on every pass (cycles, per-hit states): never shown, editing them would do nothing.
bool configNameIsInternal(const std::string& name, bool isFlag);
