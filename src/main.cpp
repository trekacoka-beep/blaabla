#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>

#include <asp/fs.hpp>

#include "hud.hpp"
#include "macro.hpp"
#include "menu.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <optional>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {

struct ModGroup {
    char const* setting;
    std::vector<std::string> patterns;
};

std::vector<ModGroup> const kGroups = {
    {"hide-globed",   {"dankmeme.globed2/"}},
    {"hide-runinfo",  {"mat.run-info/"}},
    {"hide-gdh",      {"tobyadd.gdh/"}},
    {"hide-speedrun", {"cheeseworks.speedruntimer/"}},
    {"hide-status",   {"status-monitor"}},
    {"hide-ghosts",   {"zilko.platformer_ghosts/"}},
};

std::vector<std::string> g_patterns;
float g_hideTimer = 0.f;
GJGameLevel* g_level = nullptr;

asp::fs::Path g_loadedPath;
std::optional<asp::SystemTime> g_loadedTime;

std::string trim(std::string s) {
    auto notSpace = [](unsigned char c) { return std::isspace(c) == 0; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

std::vector<std::string> parseList(std::string const& value) {
    std::vector<std::string> out;
    std::string token;
    for (char c : value + ",") {
        if (c == ',' || c == ';' || c == '\n' || c == '\r') {
            auto item = trim(token);
            if (!item.empty()) out.push_back(item);
            token.clear();
        } else {
            token += c;
        }
    }
    return out;
}

int parseColor(std::string value) {
    value = trim(value);
    if (!value.empty() && value[0] == '#') value.erase(value.begin());
    if (value.size() != 6) return 0x7CFF9A;
    int result = 0;
    for (char c : value) {
        int digit = 0;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return 0x7CFF9A;
        result = result * 16 + digit;
    }
    return result;
}

bool matches(std::string const& id, std::string const& pattern) {
    if (pattern.empty()) return false;
    if (pattern.back() == '/') return id.rfind(pattern, 0) == 0;
    return id == pattern;
}

void walk(CCNode* node, std::function<void(CCNode*)> const& fn) {
    if (!node) return;
    fn(node);
    auto children = node->getChildren();
    if (!children) return;
    for (unsigned int i = 0; i < children->count(); ++i) {
        walk(static_cast<CCNode*>(children->objectAtIndex(i)), fn);
    }
}

void reloadConfig() {
    hud::Config cfg;
    cfg.laneSide   = (int)Mod::get()->getSettingValue<int64_t>("lane-side");
    cfg.laneWidth  = (int)Mod::get()->getSettingValue<int64_t>("lane-width");
    cfg.window     = (float)Mod::get()->getSettingValue<double>("lane-window");
    cfg.showName   = Mod::get()->getSettingValue<bool>("show-name");
    cfg.background = Mod::get()->getSettingValue<bool>("background");
    cfg.color      = parseColor(Mod::get()->getSettingValue<std::string>("macro-color"));
    cfg.color2     = parseColor(Mod::get()->getSettingValue<std::string>("macro-color2"));
    cfg.borderless = Mod::get()->getSettingValue<bool>("borderless");
    cfg.hideTaskbar = Mod::get()->getSettingValue<bool>("hide-taskbar");

    {
        std::lock_guard<std::mutex> lock(hud::configMutex);
        hud::config = cfg;
    }

    g_patterns.clear();
    for (auto const& group : kGroups) {
        if (!Mod::get()->getSettingValue<bool>(group.setting)) continue;
        for (auto const& pattern : group.patterns) g_patterns.push_back(pattern);
    }
    for (auto const& id : parseList(Mod::get()->getSettingValue<std::string>("extra-ids"))) {
        g_patterns.push_back(id);
    }
}

void hideOverlays(PlayLayer* layer) {
    if (!layer || g_patterns.empty()) return;

    walk(layer, [](CCNode* node) {
        std::string id = node->getID();
        if (id.empty()) return;
        for (auto const& pattern : g_patterns) {
            if (matches(id, pattern)) {
                if (node->isVisible()) node->setVisible(false);
                return;
            }
        }
    });
}

void loadMacro(GJGameLevel* level) {
    std::string preferred = Mod::get()->getSettingValue<std::string>("macro-file");
    asp::fs::Path path;
    if (!preferred.empty()) {
        path = macro::resolve(preferred);
    } else {
        path = macro::pickForLevel(
            level ? (int)level->m_levelID : 0,
            level ? level->m_levelName : std::string{}
        );
    }
    if (path.empty()) {
        log::warn("Stream Lane: no .gdr2 macro found");
        hud::setMacro("", {});
        g_loadedPath.clear();
        g_loadedTime.reset();
        return;
    }

    auto stamp = macro::modified(path);
    if (!g_loadedPath.empty() && path == g_loadedPath && stamp == g_loadedTime) {
        return;   // already loaded and unchanged
    }

    macro::Data data;
    auto error = macro::load(path, data);
    if (!error.empty()) {
        log::warn("Stream Lane: {} ({})", error, path.string());
        hud::setMacro("", {});
        return;
    }

    g_loadedPath = path;
    g_loadedTime = stamp;
    hud::setMacro(data.name, data.notes);
    log::info("Stream Lane: loaded '{}' ({} clicks, {:.0f} fps)", data.name, data.notes.size(), data.framerate);
}

} // namespace

$on_mod(Loaded) {
    reloadConfig();
    loadMacro(nullptr);
    hud::start();
}

class $modify(StreamLanePlayLayer, PlayLayer) {
    // 2.2091 dropped the "useReplay" argument from PlayLayer::init.
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        hud::inLevel = true;
        hud::levelTime = 0.f;
        g_hideTimer = 0.f;
        g_level = level;

        macro::clearManual();
        reloadConfig();
        if (Mod::get()->getSettingValue<bool>("borderless")) {
            hud::applyBorderless();
        }
        loadMacro(level);
        hideOverlays(this);

        return true;
    }

    void startGame() {
        PlayLayer::startGame();
        hud::inLevel = true;
        hud::paused = false;
        hud::levelTime = 0.f;
        g_hideTimer = 0.f;
        reloadConfig();
        loadMacro(g_level);
        hideOverlays(this);
    }

    // Attempt restart: the macro replays from the beginning, so the clock must too.
    void resetLevel() {
        PlayLayer::resetLevel();
        hud::levelTime = 0.f;
    }

    // PlayLayer::postUpdate is declared by PlayLayer itself, so this hook only
    // runs during real gameplay.
    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        hud::levelTime = hud::levelTime.load() + dt;

        g_hideTimer += dt;
        if (g_hideTimer >= 0.5f) {
            g_hideTimer = 0.f;
            hideOverlays(this);
        }
    }

    void pauseGame(bool unfocused) {
        PlayLayer::pauseGame(unfocused);
        hud::paused = true;
    }

    void resume() {
        PlayLayer::resume();
        hud::paused = false;
        hud::inLevel = true;
    }

    void onEnter() {
        PlayLayer::onEnter();
        hud::inLevel = true;
    }

    void onExit() {
        hud::inLevel = false;
        hud::paused = false;
        PlayLayer::onExit();
    }
};

class $modify(StreamLanePauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto sprite = ButtonSprite::create("MACROS");
        sprite->setScale(0.65f);

        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(StreamLanePauseLayer::onMacros));

        auto menu = CCMenu::create(button, nullptr);
        menu->setPosition({70.f, 45.f});
        this->addChild(menu, 10);
    }

    void onMacros(CCObject*) {
        gui::openMacroMenu();
    }
};
