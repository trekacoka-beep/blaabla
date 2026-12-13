#include "macro.hpp"

#include <Geode/loader/Mod.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace macro {

namespace {

asp::fs::Path g_manual;

// Little helper over the GDR2 byte stream: varints, length-prefixed strings,
// big-endian floats and plain bytes.
class Reader {
public:
    Reader(std::uint8_t const* data, std::size_t size) : m_data(data), m_size(size) {}

    bool ok() const { return m_ok; }
    std::size_t pos() const { return m_pos; }
    std::size_t size() const { return m_size; }

    bool bytes(void* out, std::size_t count) {
        if (!m_ok || count > m_size - m_pos) {
            m_ok = false;
            return false;
        }
        std::memcpy(out, m_data + m_pos, count);
        m_pos += count;
        return true;
    }

    bool skip(std::size_t count) {
        if (!m_ok || count > m_size - m_pos) {
            m_ok = false;
            return false;
        }
        m_pos += count;
        return true;
    }

    bool u64(std::uint64_t& out) {
        out = 0;
        int shift = 0;
        while (m_ok) {
            if (m_pos >= m_size || shift > 63) {
                m_ok = false;
                return false;
            }
            std::uint8_t byte = m_data[m_pos++];
            out |= (std::uint64_t)(byte & 0x7F) << shift;
            shift += 7;
            if ((byte & 0x80) == 0) {
                return true;
            }
        }
        return false;
    }

    bool str(std::string& out) {
        std::uint64_t length = 0;
        if (!u64(length)) return false;
        if (length > 0xFFFF || length > m_size - m_pos) {
            m_ok = false;
            return false;
        }
        out.assign(reinterpret_cast<char const*>(m_data + m_pos), (std::size_t)length);
        m_pos += (std::size_t)length;
        return true;
    }

    bool f32(float& out) {
        std::uint8_t raw[4];
        if (!bytes(raw, 4)) return false;
        std::uint32_t bits = ((std::uint32_t)raw[0] << 24) | ((std::uint32_t)raw[1] << 16) |
                             ((std::uint32_t)raw[2] << 8) | (std::uint32_t)raw[3];
        std::memcpy(&out, &bits, 4);
        return true;
    }

    bool f64(double& out) {
        std::uint8_t raw[8];
        if (!bytes(raw, 8)) return false;
        std::uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) bits = (bits << 8) | raw[i];
        std::memcpy(&out, &bits, 8);
        return true;
    }

    bool boolean(bool& out) {
        std::uint8_t raw = 0;
        if (!bytes(&raw, 1)) return false;
        out = raw != 0;
        return true;
    }

private:
    std::uint8_t const* m_data = nullptr;
    std::size_t m_size = 0;
    std::size_t m_pos = 0;
    bool m_ok = true;
};

std::vector<std::uint8_t> readFile(asp::fs::Path const& path) {
    auto result = asp::fs::read(path);
    if (!result) return {};
    return std::move(result).unwrap();
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = (char)std::tolower((unsigned char)c);
    return out;
}

// asp::fs returns the extension without the dot.
bool isMacroFile(asp::fs::Path const& path) {
    auto extension = path.extension();
    return extension && lower(*extension) == "gdr2";
}

std::string stemOf(asp::fs::Path const& path) {
    auto stem = path.stem();
    return stem ? std::string(*stem) : std::string{};
}

asp::fs::Path macroFolder() {
    auto configRoot = geode::Mod::get()->getConfigDir();
    asp::fs::Path folder = configRoot / "macros";
    if (auto parent = configRoot.parent()) {
        auto clickIndicators = asp::fs::Path(*parent) / "bogdoner.click-indicators" / "macros";
        if (clickIndicators.exists()) folder = clickIndicators;
    }
    return folder;
}

bool readHeader(Reader& reader, Entry& out) {
    char magic[3] = {};
    std::uint64_t version = 0, gameVersion = 0, seed = 0, coins = 0, botVersion = 0, levelId = 0;
    std::string inputTag, author, description, botName, levelName;
    float duration = 0.f;
    double framerate = 240.0;
    bool ldm = false, platformer = false;

    bool good = reader.bytes(magic, 3) && std::memcmp(magic, "GDR", 3) == 0 &&
                reader.u64(version) && reader.str(inputTag) && reader.str(author) && reader.str(description) &&
                reader.f32(duration) && reader.u64(gameVersion) && reader.f64(framerate) &&
                reader.u64(seed) && reader.u64(coins) && reader.boolean(ldm) && reader.boolean(platformer) &&
                reader.str(botName) && reader.u64(botVersion) && reader.u64(levelId) && reader.str(levelName);
    if (!good) return false;

    out.levelId = (std::uint32_t)levelId;
    out.levelName = levelName;
    return true;
}

} // namespace

std::string load(asp::fs::Path const& path, Data& out) {
    auto raw = readFile(path);
    if (raw.size() < 16) {
        return "file is too small";
    }

    Reader reader(raw.data(), raw.size());

    char magic[3] = {};
    if (!reader.bytes(magic, 3) || std::memcmp(magic, "GDR", 3) != 0) {
        return "not a GDR macro";
    }

    std::uint64_t version = 0, gameVersion = 0, seed = 0, coins = 0, botVersion = 0, levelId = 0;
    std::string inputTag, author, description, botName, levelName;
    float duration = 0.f;
    double framerate = 240.0;
    bool ldm = false, platformer = false;

    if (!reader.u64(version) || !reader.str(inputTag) || !reader.str(author) || !reader.str(description)) {
        return "broken header";
    }
    if (!reader.f32(duration) || !reader.u64(gameVersion) || !reader.f64(framerate)) {
        return "broken header";
    }
    if (!reader.u64(seed) || !reader.u64(coins) || !reader.boolean(ldm) || !reader.boolean(platformer)) {
        return "broken header";
    }
    if (!reader.str(botName) || !reader.u64(botVersion) || !reader.u64(levelId) || !reader.str(levelName)) {
        return "broken header";
    }

    (void)version; (void)author; (void)description; (void)duration;
    (void)gameVersion; (void)seed; (void)coins; (void)ldm;
    (void)botName; (void)botVersion; (void)levelId; (void)levelName;

    // Level-wide extension block.
    std::uint64_t extensionSize = 0;
    if (!reader.u64(extensionSize) || !reader.skip((std::size_t)extensionSize)) {
        return "broken extension block";
    }

    std::uint64_t deathCount = 0;
    if (!reader.u64(deathCount)) {
        return "broken death block";
    }
    for (std::uint64_t i = 0; i < deathCount; ++i) {
        std::uint64_t delta = 0;
        if (!reader.u64(delta)) return "broken death block";
    }

    std::uint64_t totalInputs = 0;
    std::uint64_t player1Inputs = 0;
    if (!reader.u64(totalInputs) || !reader.u64(player1Inputs)) {
        return "broken input block";
    }

    // A non-empty input tag means every input carries its own extension blob,
    // which has to be skipped to stay in sync with the stream.
    bool hasInputExtension = !inputTag.empty();

    double fps = framerate > 1.0 ? framerate : 240.0;

    out.name = stemOf(path);
    out.framerate = fps;
    out.notes.clear();
    out.notes.reserve((std::size_t)totalInputs / 2 + 8);

    std::uint64_t frame = 0;
    std::uint64_t remainingP1 = player1Inputs;

    while (reader.ok() && reader.pos() < reader.size()) {
        std::uint64_t packed = 0;
        if (!reader.u64(packed)) break;

        std::uint64_t delta = 0;
        bool down = false;
        bool player2 = remainingP1 == 0;

        if (platformer) {
            delta = packed >> 3;
            down = (packed & 1) != 0;
        } else {
            delta = packed >> 1;
            down = (packed & 1) != 0;
        }

        if (hasInputExtension) {
            std::uint64_t inputExtensionSize = 0;
            if (!reader.u64(inputExtensionSize) || !reader.skip((std::size_t)inputExtensionSize)) break;
        }

        frame += delta;

        if (down) {
            hud::Note note;
            note.time = (float)((double)frame / fps);
            note.player2 = player2;
            note.down = true;
            out.notes.push_back(note);
        }

        if (remainingP1 > 0) {
            --remainingP1;
            if (remainingP1 == 0) {
                frame = 0;   // player 2 timings start from zero again
            }
        }
    }

    if (out.notes.empty()) {
        return "no inputs in macro";
    }

    return {};
}

std::vector<Entry> list() {
    std::vector<Entry> entries;
    auto folder = macroFolder();
    if (!folder.exists()) {
        return entries;
    }

    auto iterator = asp::fs::iterDir(folder);
    if (!iterator) {
        return entries;
    }

    for (auto result : iterator.unwrap()) {
        if (!result) continue;
        auto& entry = result.unwrap();
        if (!entry.isFile() || !isMacroFile(entry.path)) continue;

        Entry out;
        auto raw = readFile(entry.path);
        if (raw.size() < 16) continue;

        Reader reader(raw.data(), raw.size());
        if (!readHeader(reader, out)) continue;

        out.path = entry.path;
        out.time = modified(entry.path);
        entries.push_back(std::move(out));
    }

    std::sort(entries.begin(), entries.end(), [](Entry const& a, Entry const& b) {
        return lower(stemOf(a.path)) < lower(stemOf(b.path));
    });
    return entries;
}

std::optional<asp::SystemTime> modified(asp::fs::Path const& path) {
    auto meta = asp::fs::metadata(path);
    if (!meta) return std::nullopt;
    return meta.unwrap().modifiedAt;
}

std::string displayName(asp::fs::Path const& path) {
    return stemOf(path);
}

asp::fs::Path resolve(std::string const& preferred) {
    auto folder = macroFolder();

    if (!preferred.empty()) {
        asp::fs::Path direct(preferred);
        if (direct.exists()) return direct;
        asp::fs::Path inside = folder / preferred;
        if (inside.exists()) return inside;
    }

    asp::fs::Path newest;
    std::optional<asp::SystemTime> newestTime;
    if (folder.exists()) {
        auto iterator = asp::fs::iterDir(folder);
        if (iterator) {
            for (auto result : iterator.unwrap()) {
                if (!result) continue;
                auto& entry = result.unwrap();
                if (!entry.isFile() || !isMacroFile(entry.path)) continue;

                auto time = modified(entry.path);
                if (newest.empty() || (time && (!newestTime || *time > *newestTime))) {
                    newest = entry.path;
                    newestTime = time;
                }
            }
        }
    }
    return newest;
}

asp::fs::Path pickForLevel(int levelId, std::string const& levelName) {
    if (!g_manual.empty()) {
        if (g_manual.exists()) return g_manual;
        g_manual.clear();
    }

    auto entries = list();
    if (entries.empty()) {
        return {};
    }

    if (levelId > 0) {
        for (auto const& entry : entries) {
            if ((int)entry.levelId == levelId) return entry.path;
        }
    }

    std::string wanted = lower(levelName);
    if (!wanted.empty()) {
        for (auto const& entry : entries) {
            if (lower(entry.levelName) == wanted) return entry.path;
        }
    }

    auto best = std::max_element(entries.begin(), entries.end(), [](Entry const& a, Entry const& b) {
        return a.time < b.time;
    });
    return best != entries.end() ? best->path : asp::fs::Path{};
}

void setManual(asp::fs::Path const& path) {
    g_manual = path;
}

void clearManual() {
    g_manual.clear();
}

} // namespace macro
