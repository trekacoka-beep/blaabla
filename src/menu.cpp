#include "menu.hpp"

#include "hud.hpp"
#include "macro.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace {

constexpr int kPerPage = 7;

class MacroLayer : public cocos2d::CCLayerColor {
public:
    static MacroLayer* create() {
        auto win = cocos2d::CCDirector::sharedDirector()->getWinSize();
        auto layer = new MacroLayer();
        if (layer && layer->initWithColor(cocos2d::ccc4(0, 0, 0, 190), win.width, win.height)) {
            layer->autorelease();
            layer->build();
            return layer;
        }
        CC_SAFE_DELETE(layer);
        return nullptr;
    }

    void build() {
        m_entries = macro::list();
        m_pages = std::max(1, (int)((m_entries.size() + kPerPage - 1) / kPerPage));
        m_page = 0;

        auto win = cocos2d::CCDirector::sharedDirector()->getWinSize();
        this->setKeypadEnabled(true);
        this->setTouchEnabled(true);

        auto title = cocos2d::CCLabelBMFont::create("SELECT MACRO", "bigFont.fnt");
        title->setScale(0.8f);
        title->setPosition({win.width / 2, win.height - 45});
        this->addChild(title, 2);

        auto closeLabel = cocos2d::CCLabelBMFont::create("X", "bigFont.fnt");
        auto closeBtn = cocos2d::CCMenuItemLabel::create(closeLabel, this, menu_selector(MacroLayer::onClose));
        auto closeMenu = cocos2d::CCMenu::create(closeBtn, nullptr);
        closeMenu->setPosition({win.width - 40, win.height - 40});
        this->addChild(closeMenu, 3);

        if (m_entries.empty()) {
            auto empty = cocos2d::CCLabelBMFont::create("No .gdr2 macros found", "bigFont.fnt");
            empty->setScale(0.5f);
            empty->setPosition({win.width / 2, win.height / 2});
            this->addChild(empty, 2);
            return;
        }

        rebuild();
    }

    void rebuild() {
        if (m_menu) {
            m_menu->removeFromParentAndCleanup(true);
            m_menu = nullptr;
        }
        if (m_pageLabel) {
            m_pageLabel->removeFromParentAndCleanup(true);
            m_pageLabel = nullptr;
        }

        auto win = cocos2d::CCDirector::sharedDirector()->getWinSize();
        m_menu = cocos2d::CCMenu::create();
        m_menu->setPosition({0, 0});
        this->addChild(m_menu, 2);

        int start = m_page * kPerPage;
        int end = std::min((int)m_entries.size(), start + kPerPage);

        float y = win.height - 95;
        for (int i = start; i < end; ++i) {
            std::string name = macro::displayName(m_entries[i].path);
            auto label = cocos2d::CCLabelBMFont::create(name.c_str(), "bigFont.fnt");
            label->setScale(0.45f);
            auto item = cocos2d::CCMenuItemLabel::create(label, this, menu_selector(MacroLayer::onPick));
            item->setTag(i);
            item->setPosition({win.width / 2, y});
            m_menu->addChild(item);
            y -= 38.f;
        }

        if (m_pages > 1) {
            auto prev = cocos2d::CCMenuItemLabel::create(
                cocos2d::CCLabelBMFont::create("<", "bigFont.fnt"), this, menu_selector(MacroLayer::onPrev));
            prev->setPosition({45, 45});
            m_menu->addChild(prev);

            auto next = cocos2d::CCMenuItemLabel::create(
                cocos2d::CCLabelBMFont::create(">", "bigFont.fnt"), this, menu_selector(MacroLayer::onNext));
            next->setPosition({win.width - 45, 45});
            m_menu->addChild(next);

            char buffer[64];
            std::snprintf(buffer, sizeof(buffer), "%d / %d", m_page + 1, m_pages);
            m_pageLabel = cocos2d::CCLabelBMFont::create(buffer, "bigFont.fnt");
            m_pageLabel->setScale(0.55f);
            m_pageLabel->setPosition({win.width / 2, 45});
            this->addChild(m_pageLabel, 2);
        }
    }

    void onPick(cocos2d::CCObject* sender) {
        if (!sender) return;
        int index = ((cocos2d::CCNode*)sender)->getTag();
        if (index < 0 || index >= (int)m_entries.size()) return;

        macro::Data data;
        auto error = macro::load(m_entries[index].path, data);
        if (!error.empty()) {
            log::warn("Stream Lane: {} ({})", error, m_entries[index].path.string());
            return;
        }

        macro::setManual(m_entries[index].path);
        hud::setMacro(data.name, data.notes);
        log::info("Stream Lane: manual macro '{}'", data.name);
        this->removeFromParentAndCleanup(true);
    }

    void onPrev(cocos2d::CCObject*) {
        if (m_page > 0) {
            --m_page;
            rebuild();
        }
    }

    void onNext(cocos2d::CCObject*) {
        if (m_page + 1 < m_pages) {
            ++m_page;
            rebuild();
        }
    }

    void onClose(cocos2d::CCObject*) {
        this->removeFromParentAndCleanup(true);
    }

    void keyBackClicked() override {
        this->removeFromParentAndCleanup(true);
    }

private:
    std::vector<macro::Entry> m_entries;
    cocos2d::CCMenu* m_menu = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    int m_page = 0;
    int m_pages = 1;
};

} // namespace

void gui::openMacroMenu() {
    auto scene = cocos2d::CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    if (auto layer = MacroLayer::create()) {
        scene->addChild(layer, 1000);
    }
}
