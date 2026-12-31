// CPS counting follows Inputs Viewer by Khronophobia (GPL-3.0):
// https://github.com/Khronophobia/Inputs-Viewer
#include <Geode/Geode.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/GJGameLevel.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

using namespace geode::prelude;

// Menu switches, saved between sessions
static bool enabled(char const* key, bool fallback) {
    return Mod::get()->getSavedValue<bool>(key, fallback);
}

// Speed is stored as a percentage
static int speedPercent() {
    return static_cast<int>(Mod::get()->getSavedValue<int64_t>("speed", 100));
}
static float speedFactor() {
    return speedPercent() / 100.f;
}
static bool cheatsOn() {
    return enabled("noclip", false) || enabled("hitboxes", false) || speedPercent() != 100;
}

struct Stats {
    bool cheated = false;   // a cheat was used in this run
    bool hit = false;       // noclip saved the player this frame
    bool wasHit = false;
    unsigned deaths = 0;
    unsigned frames = 0;
    unsigned hitFrames = 0;
};
static Stats g_stats;
static int g_startPosStep = 0;   // set by the menu, used once the game resumes

// One on-screen line: current CPS / max CPS / total clicks
class CpsCounter : public CCNode {
    CCLabelBMFont* m_label = nullptr;
    unsigned m_count = 0;      // clicks in the current window
    unsigned m_shown = 0;      // CPS on screen
    unsigned m_max = 0;
    unsigned m_total = 0;
    float m_timeWarp = 1.f;
    float m_interval = 1.f;    // one real second, in game time
    bool m_perSecond = false;

    float interval() const {
        return m_timeWarp * speedFactor();
    }

    bool init(float timeWarp) {
        if (!CCNode::init()) return false;
        m_timeWarp = timeWarp;
        m_perSecond = Mod::get()->getSettingValue<std::string>("cps-calculation") == "Per Second";

        m_label = CCLabelBMFont::create("", "bigFont.fnt");
        m_label->setAnchorPoint({ 0.f, 1.f });
        m_label->setScale(0.4f);
        m_label->setOpacity(160);
        this->addChild(m_label);
        this->refresh();
        this->scheduleUpdate();

        if (m_perSecond) {
            m_interval = this->interval();
            this->schedule(schedule_selector(CpsCounter::tick), m_interval);
        }
        return true;
    }

    void refresh() {
        m_label->setString(fmt::format("{}/{}/{} CPS", m_shown, m_max, m_total).c_str());
    }

    void show(unsigned cps) {
        m_shown = cps;
        m_max = std::max(m_max, cps);
        this->refresh();
    }

    void update(float) override {
        m_label->setVisible(enabled("show-cps", true));
        if (m_perSecond && m_interval != this->interval()) {
            m_interval = this->interval();
            this->unschedule(schedule_selector(CpsCounter::tick));
            this->schedule(schedule_selector(CpsCounter::tick), m_interval);
        }
    }

    // Per Second mode: publish the window, then start a new one
    void tick(float) {
        this->show(m_count);
        m_count = 0;
    }

    // Real-Time mode: a click leaves the count one second after it happened
    void expire() {
        --m_count;
        this->show(m_count);
    }

public:
    static CpsCounter* create(float timeWarp) {
        auto ret = new CpsCounter();
        if (ret->init(timeWarp)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    void press() {
        m_label->setColor({ 0, 255, 0 });
        ++m_total;
        ++m_count;
        if (m_perSecond) {
            this->refresh();
            return;
        }
        // Delay is scaled by time warp and speed so it stays one real second
        this->runAction(CCSequence::createWithTwoActions(
            CCDelayTime::create(this->interval()),
            CCCallFunc::create(this, callfunc_selector(CpsCounter::expire))
        ));
        this->show(m_count);
    }

    void release() {
        m_label->setColor({ 255, 255, 255 });
    }

    void setTimeWarp(float timeWarp) {
        m_timeWarp = timeWarp;
    }

    void resetStats() {
        m_max = 0;
        m_total = 0;
        this->refresh();
    }
};

// Every readout except CPS, stacked under it
class Hud : public CCNode {
    std::array<CCLabelBMFont*, 5> m_lines {};
    CCDrawNode* m_dot = nullptr;
    unsigned m_frames = 0;
    float m_fps = 0.f;
    std::chrono::steady_clock::time_point m_since = std::chrono::steady_clock::now();

    bool init() override {
        if (!CCNode::init()) return false;
        for (auto& line : m_lines) {
            line = CCLabelBMFont::create("", "bigFont.fnt");
            line->setAnchorPoint({ 0.f, 1.f });
            line->setScale(0.4f);
            line->setOpacity(160);
            this->addChild(line);
        }
        m_dot = CCDrawNode::create();
        m_dot->setPosition({ 4.f, 29.f });   // top left corner of the screen
        this->addChild(m_dot);
        this->scheduleUpdate();
        return true;
    }

    void update(float) override {
        // Real clock, so speed and time warp don't change the FPS reading
        ++m_frames;
        auto now = std::chrono::steady_clock::now();
        std::chrono::duration<float> elapsed = now - m_since;
        if (elapsed.count() >= 0.5f) {
            m_fps = m_frames / elapsed.count();
            m_frames = 0;
            m_since = now;
        }

        float y = 0.f;
        size_t index = 0;
        auto add = [&](bool show, std::string const& text, ccColor3B color) {
            auto line = m_lines[index++];
            line->setVisible(show);
            if (!show) return;
            line->setString(text.c_str());
            line->setColor(color);
            line->setPosition({ 0.f, y });
            y -= 15.f;
        };

        ccColor3B white { 255, 255, 255 };
        auto play = PlayLayer::get();
        bool cheating = g_stats.cheated || cheatsOn();
        float accuracy = g_stats.frames
            ? 100.f * (g_stats.frames - g_stats.hitFrames) / g_stats.frames
            : 100.f;

        m_dot->clear();
        m_dot->setVisible(enabled("show-cheat", true));
        m_dot->drawDot({ 0.f, 0.f }, 4.f,
            cheating ? ccColor4F { 1.f, 0.2f, 0.2f, 1.f } : ccColor4F { 0.2f, 1.f, 0.2f, 1.f });

        add(enabled("show-fps", false), fmt::format("{:.0f} FPS", m_fps), white);
        add(play && enabled("show-attempts", false),
            fmt::format("Attempt {}", play ? play->m_attempts : 0), white);
        add(play && enabled("show-percent", false),
            fmt::format("{:.2f}%", play ? play->getCurrentPercent() : 0.f), white);
        add(enabled("show-accuracy", false), fmt::format("Accuracy {:.2f}%", accuracy), white);
        add(enabled("show-deaths", false), fmt::format("Noclip deaths {}", g_stats.deaths), white);
    }

public:
    CREATE_FUNC(Hud);
};

class HackMenu : public Popup {
    CCLabelBMFont* m_speedLabel = nullptr;

    bool init() {
        if (!Popup::init(420.f, 300.f)) return false;
        this->setTitle("ClaudeHack");

        this->addRow("CPS Counter", "show-cps", true, 30.f, 250.f);
        this->addRow("Cheat Indicator", "show-cheat", true, 30.f, 225.f);
        this->addRow("FPS", "show-fps", false, 30.f, 200.f);
        this->addRow("Attempts", "show-attempts", false, 30.f, 175.f);
        this->addRow("Percentage", "show-percent", false, 30.f, 150.f);
        this->addRow("Auto Practice", "auto-practice", false, 30.f, 125.f);
        this->addRow("Instant Respawn", "instant-respawn", false, 30.f, 100.f);

        this->addRow("Noclip", "noclip", false, 230.f, 250.f);
        this->addRow("Noclip Accuracy", "show-accuracy", false, 230.f, 225.f);
        this->addRow("Noclip Deaths", "show-deaths", false, 230.f, 200.f);
        this->addRow("No Death Effect", "no-death-effect", false, 230.f, 175.f);
        this->addRow("Hide Attempt Text", "hide-attempt-text", false, 230.f, 150.f);
        this->addRow("Show Hitboxes", "hitboxes", false, 230.f, 125.f);
        this->addRow("Hide Player", "hide-player", false, 230.f, 100.f);

        auto startPos = CCLabelBMFont::create("StartPos", "bigFont.fnt");
        startPos->setScale(0.45f);
        startPos->setPosition({ 210.f, 30.f });
        m_mainLayer->addChild(startPos);
        this->addStartPosArrow("<", -1, 130.f);
        this->addStartPosArrow(">", 1, 290.f);

        m_speedLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_speedLabel->setScale(0.45f);
        m_speedLabel->setPosition({ 210.f, 65.f });
        m_mainLayer->addChild(m_speedLabel);
        this->addArrow("-", -1, 130.f);
        this->addArrow("+", 1, 290.f);
        this->updateSpeedLabel();
        return true;
    }

    void addRow(char const* text, char const* key, bool fallback, float x, float y) {
        auto toggle = CCMenuItemExt::createTogglerWithStandardSprites(0.6f, [key, fallback](CCMenuItemToggler*) {
            Mod::get()->setSavedValue<bool>(key, !enabled(key, fallback));
        });
        toggle->toggle(enabled(key, fallback));
        toggle->setPosition({ x, y });
        m_buttonMenu->addChild(toggle);

        auto label = CCLabelBMFont::create(text, "bigFont.fnt");
        label->setAnchorPoint({ 0.f, 0.5f });
        label->setScale(0.35f);
        label->setPosition({ x + 20.f, y });
        m_mainLayer->addChild(label);
    }

    void addArrow(char const* text, int step, float x) {
        auto button = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create(text),
            [this, step](CCMenuItemSpriteExtra*) {
                static constexpr std::array<int, 7> speeds { 25, 50, 75, 100, 125, 150, 200 };
                int index = 3;
                for (int i = 0; i < 7; ++i) {
                    if (speeds[i] == speedPercent()) index = i;
                }
                index = std::clamp(index + step, 0, 6);
                Mod::get()->setSavedValue<int64_t>("speed", speeds[index]);
                this->updateSpeedLabel();
            }
        );
        button->setScale(0.7f);
        button->m_baseScale = 0.7f;
        button->setPosition({ x, 65.f });
        m_buttonMenu->addChild(button);
    }

    void addStartPosArrow(char const* text, int step, float x) {
        auto button = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create(text),
            [step](CCMenuItemSpriteExtra*) {
                g_startPosStep += step;
                Notification::create("StartPos changes when you resume")->show();
            }
        );
        button->setScale(0.7f);
        button->m_baseScale = 0.7f;
        button->setPosition({ x, 30.f });
        m_buttonMenu->addChild(button);
    }

    void updateSpeedLabel() {
        m_speedLabel->setString(fmt::format("Speed {}%", speedPercent()).c_str());
    }

public:
    static HackMenu* create() {
        auto ret = new HackMenu();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(HackPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        menu->setPosition({ 0.f, 0.f });
        auto button = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("CH"),
            [](CCMenuItemSpriteExtra*) { HackMenu::create()->show(); }
        );
        button->setPosition({ CCDirector::get()->getWinSize().width - 35.f, 30.f });
        menu->addChild(button);
        this->addChild(menu, 10);
    }
};

class $modify(CpsGameLayer, GJBaseGameLayer) {
    struct Fields {
        Ref<CpsCounter> m_p1;
        Ref<CpsCounter> m_p2;
        float m_timeWarp = 1.f;
    };

    void setupLevelStart(LevelSettingsObject* settings) {
        GJBaseGameLayer::setupLevelStart(settings);
        if (m_fields->m_p1 || !m_uiLayer) return;

        auto top = CCDirector::get()->getWinSize().height;

        g_stats = {};
        auto hud = Hud::create();
        hud->setPosition({ 5.f, top - 39.f });
        m_uiLayer->addChild(hud);

        m_fields->m_p1 = CpsCounter::create(m_fields->m_timeWarp);
        m_fields->m_p1->setPosition({ 18.f, top - 5.f });
        m_uiLayer->addChild(m_fields->m_p1);

        if (m_level && m_level->m_twoPlayerMode) {
            m_fields->m_p2 = CpsCounter::create(m_fields->m_timeWarp);
            m_fields->m_p2->setPosition({ 18.f, top - 22.f });
            m_uiLayer->addChild(m_fields->m_p2);
        }
    }

    void resetLevelVariables() {
        GJBaseGameLayer::resetLevelVariables();
        bool reset = Mod::get()->getSettingValue<bool>("reset-per-attempt");
        for (CpsCounter* counter : { m_fields->m_p1.data(), m_fields->m_p2.data() }) {
            if (!counter) continue;
            counter->release();
            if (reset) counter->resetStats();
        }
    }

    void applyTimeWarp(float timeWarp) {
        GJBaseGameLayer::applyTimeWarp(timeWarp);
        m_fields->m_timeWarp = timeWarp;
        if (m_fields->m_p1) m_fields->m_p1->setTimeWarp(timeWarp);
        if (m_fields->m_p2) m_fields->m_p2->setTimeWarp(timeWarp);
    }

    CpsCounter* counterFor(PlayerObject* player) {
        if (player == m_player1) return m_fields->m_p1;
        if (player == m_player2 && m_level && m_level->m_twoPlayerMode) return m_fields->m_p2;
        return nullptr;
    }
};

class $modify(PlayerObject) {
    CpsCounter* counter() {
        auto layer = static_cast<CpsGameLayer*>(GJBaseGameLayer::get());
        return layer ? layer->counterFor(this) : nullptr;
    }

    void playDeathEffect() {
        if (!enabled("no-death-effect", false)) PlayerObject::playDeathEffect();
    }

    bool pushButton(PlayerButton button) {
        auto result = PlayerObject::pushButton(button);
        if (button == PlayerButton::Jump) {
            if (auto c = this->counter()) c->press();
        }
        return result;
    }

    bool releaseButton(PlayerButton button) {
        auto result = PlayerObject::releaseButton(button);
        if (button == PlayerButton::Jump) {
            if (auto c = this->counter()) c->release();
        }
        return result;
    }
};

class $modify(HackPlayLayer, PlayLayer) {
    struct Fields {
        std::vector<StartPosObject*> m_startPositions;
        bool m_drewHitboxes = false;
        bool m_hidPlayer = false;
    };

    void addObject(GameObject* object) {
        PlayLayer::addObject(object);
        // 31 is the StartPos object
        if (object->m_objectID == 31) {
            m_fields->m_startPositions.push_back(static_cast<StartPosObject*>(object));
        }
    }

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        g_startPosStep = 0;
        std::sort(m_fields->m_startPositions.begin(), m_fields->m_startPositions.end(),
            [](auto a, auto b) { return a->getPositionX() < b->getPositionX(); });
        if (enabled("auto-practice", false)) this->togglePracticeMode(true);
    }

    void switchStartPos(int step) {
        auto& list = m_fields->m_startPositions;
        if (list.empty()) {
            Notification::create("This level has no StartPos")->show();
            return;
        }
        // -1 means the start of the level
        int count = static_cast<int>(list.size());
        int index = -1;
        for (int i = 0; i < count; ++i) {
            if (list[i] == m_startPosObject) index = i;
        }
        index = (index + 1 + step) % (count + 1);
        if (index < 0) index += count + 1;
        --index;

        auto target = index < 0 ? nullptr : list[index];
        this->setStartPosObject(target);
        m_isTestMode = target != nullptr;
        this->resetLevel();
        this->startMusic();
        Notification::create(fmt::format("StartPos {}/{}", index + 1, count))->show();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        // The anticheat spike must still go through
        if (object != m_anticheatSpike && enabled("noclip", false)) {
            g_stats.hit = true;
            g_stats.cheated = true;
            return;
        }
        PlayLayer::destroyPlayer(player, object);

        if (enabled("instant-respawn", false) && m_player1->m_isDead) {
            // Wait until the game has finished handling the death
            queueInMainThread([self = Ref<PlayLayer>(this)] {
                if (!self->isRunning() || !self->m_player1->m_isDead) return;
                self->stopActionByTag(16);   // the game's own delayed respawn
                self->delayedResetLevel();
            });
        }
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (cheatsOn()) g_stats.cheated = true;

        ++g_stats.frames;
        if (g_stats.hit) {
            ++g_stats.hitFrames;
            if (!g_stats.wasHit) ++g_stats.deaths;
        }
        g_stats.wasHit = g_stats.hit;
        g_stats.hit = false;

        if (m_attemptLabel) m_attemptLabel->setVisible(!enabled("hide-attempt-text", false));

        // Only undo what these switches changed, so the game's own options still work
        if (enabled("hitboxes", false)) {
            m_isDebugDrawEnabled = true;
            this->updateDebugDraw();
            if (m_debugDrawNode) m_debugDrawNode->setVisible(true);
            m_fields->m_drewHitboxes = true;
        }
        else if (m_fields->m_drewHitboxes) {
            m_isDebugDrawEnabled = false;
            if (m_debugDrawNode) {
                m_debugDrawNode->clear();
                m_debugDrawNode->setVisible(false);
            }
            m_fields->m_drewHitboxes = false;
        }

        bool hide = enabled("hide-player", false);
        if (hide || m_fields->m_hidPlayer) {
            if (m_player1) m_player1->toggleVisibility(!hide);
            if (m_player2 && m_gameState.m_isDualMode) m_player2->toggleVisibility(!hide);
            m_fields->m_hidPlayer = hide;
        }

        if (g_startPosStep != 0) {
            int step = g_startPosStep;
            g_startPosStep = 0;
            queueInMainThread([self = Ref<PlayLayer>(this), step] {
                if (self->isRunning()) {
                    static_cast<HackPlayLayer*>(self.data())->switchStartPos(step);
                }
            });
        }
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        // Only a fresh run from the start clears the cheat flag
        bool cheated = g_stats.cheated && (m_isPracticeMode || m_isPlatformer);
        g_stats = {};
        g_stats.cheated = cheated;
    }

    // Safe mode: a cheated run is treated like a test run
    void levelComplete() {
        bool testMode = m_isTestMode;
        if (g_stats.cheated || cheatsOn()) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = testMode;
    }

    void showNewBest(bool newReward, int orbs, int diamonds, bool demonKey, bool noRetry, bool noTitle) {
        if (g_stats.cheated || cheatsOn()) return;
        PlayLayer::showNewBest(newReward, orbs, diamonds, demonKey, noRetry, noTitle);
    }

    void pauseGame(bool unfocused) {
        PlayLayer::pauseGame(unfocused);
        auto layer = static_cast<CpsGameLayer*>(static_cast<GJBaseGameLayer*>(this));
        if (layer->m_fields->m_p1) layer->m_fields->m_p1->release();
        if (layer->m_fields->m_p2) layer->m_fields->m_p2->release();
    }
};

class $modify(GJGameLevel) {
    void savePercentage(int percent, bool isPracticeMode, int clicks, int attempts, bool isChkValid) {
        if (PlayLayer::get() && (g_stats.cheated || cheatsOn())) return;
        GJGameLevel::savePercentage(percent, isPracticeMode, clicks, attempts, isChkValid);
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        CCScheduler::update(PlayLayer::get() ? dt * speedFactor() : dt);
    }
};
