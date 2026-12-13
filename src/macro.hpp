#pragma once

#include "hud.hpp"

#include <asp/fs.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace macro {

struct Entry {
    asp::fs::Path path;
    std::uint32_t levelId = 0;
    std::string levelName;
    std::optional<asp::SystemTime> time;
};

struct Data {
    std::string name;
    double framerate = 240.0;
    std::vector<hud::Note> notes;
};

// Loads a macro and returns an error text (empty string means success).
std::string load(asp::fs::Path const& path, Data& out);

// Every .gdr2 macro in the Click Indicators folder.
std::vector<Entry> list();

// Resolves a file name (or a full path) to a real path.
asp::fs::Path resolve(std::string const& preferred);

// Picks the macro for a level (by level ID, then by name, else the newest).
asp::fs::Path pickForLevel(int levelId, std::string const& levelName);

// Last modification time of a file, if it can be read.
std::optional<asp::SystemTime> modified(asp::fs::Path const& path);

// File name without the .gdr2 extension, for display.
std::string displayName(asp::fs::Path const& path);

void setManual(asp::fs::Path const& path);
void clearManual();

} // namespace macro
