#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJGameLevel.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <algorithm>
#include <vector>

using namespace geode::prelude;

namespace {
    PlayerObject* ghost[2] = {nullptr, nullptr};
    CCDrawNode* path = nullptr;
    bool simulating = false, ghostDead = false, ownInput = false;
    bool holding = false;   // lo que el juego tiene presionado
    bool tainted = false;   // modo seguro
    int pendingAt = -1, pendingLen = 0, nextThink = 0;
    int tick = 0, releaseLeft = 0, pressAt = -1, releaseAt = -1, delayUsed = 0;

    bool on(char const* k) { return Mod::get()->getSettingValue<bool>(k); }
    int num(char const* k) { return (int)Mod::get()->getSettingValue<int64_t>(k); }

    void resetState() {
        holding = false; tick = 0; releaseLeft = 0;
        pressAt = releaseAt = -1; delayUsed = 0;
        pendingAt = -1; nextThink = 0;
        if (path) path->clear();
    }

    void copyState(PlayerObject* g, PlayerObject* p) {
        g->copyAttributes(p);
        g->m_position = p->m_position;
        g->setPosition(p->getPosition());
        g->setRotation(p->getRotation());
        g->m_yVelocity = p->m_yVelocity;
        g->m_playerSpeed = p->m_playerSpeed;
        g->m_gravityMod = p->m_gravityMod;
        g->m_vehicleSize = p->m_vehicleSize;
        g->setScale(p->getScale());
        g->m_isShip = p->m_isShip;
        g->m_isBird = p->m_isBird;
        g->m_isBall = p->m_isBall;
        g->m_isDart = p->m_isDart;
        g->m_isRobot = p->m_isRobot;
        g->m_isSpider = p->m_isSpider;
        g->m_isSwing = p->m_isSwing;
        g->m_isUpsideDown = p->m_isUpsideDown;
        g->m_isOnGround = p->m_isOnGround;
        g->m_isOnSlope = p->m_isOnSlope;
        g->m_wasOnSlope = p->m_wasOnSlope;
        g->m_isDashing = p->m_isDashing;
        g->m_holdingButtons = p->m_holdingButtons;
        g->m_jumpBuffered = p->m_jumpBuffered;
        g->m_stateRingJump = p->m_stateRingJump;
    }

    // Plan: cambiar la entrada en el tick "at" durante "len" ticks.
    struct Plan { int at; int len; };

    // Devuelve cuantos ticks sobrevive (horizon = sobrevivio todo)
    int simulate(GJBaseGameLayer* gl, Plan plan, int horizon, bool draw) {
        int players = gl->m_gameState.m_isDualMode ? 2 : 1;
        PlayerObject* real[2] = {gl->m_player1, gl->m_player2};
        float dt = 0.25f * std::min(1.f, gl->m_gameState.m_timeWarp);
        int best = horizon;

        simulating = true;
        for (int n = 0; n < players; n++) {
            auto g = ghost[n];
            copyState(g, real[n]);
            ghostDead = false;
            bool down = holding;
            for (int i = 0; i < horizon; i++) {
                bool want = holding;
                if (plan.at >= 0 && i >= plan.at && i < plan.at + plan.len) want = !holding;
                if (want != down) {
                    if (want) g->pushButton(PlayerButton::Jump);
                    else g->releaseButton(PlayerButton::Jump);
                    down = want;
                }
                auto before = g->getPosition();
                g->m_collisionLogTop->removeAllObjects();
                g->m_collisionLogBottom->removeAllObjects();
                g->m_collisionLogLeft->removeAllObjects();
                g->m_collisionLogRight->removeAllObjects();
                g->update(dt);
                gl->checkCollisions(g, dt, false);
                if (ghostDead) { best = std::min(best, i); break; }
                g->updateRotation(dt);
                if (draw && path)
                    path->drawSegment(before, g->getPosition(), .5f,
                        ccc4f(0.f, 1.f, .4f, 1.f));
            }
        }
        simulating = false;
        return best;
    }

    void send(GJBaseGameLayer* gl, bool down) {
        ownInput = true;
        gl->handleButton(down, 1, true);
        ownInput = false;
        holding = down;
    }

    // Version ligera: pocas simulaciones y el plan queda agendado
    void think(GJBaseGameLayer* gl) {
        int h = num("lookahead");
        if (path) path->clear();

        int keep = simulate(gl, {-1, 0}, h, on("show-path"));
        if (keep >= h) { nextThink = tick + 8; return; }

        int bestAt = -1, bestLen = 0, bestLife = keep;
        for (int len : {3, num("hold-length"), h}) {
            int at = std::max(0, std::min(keep, 40) - 3);
            for (int tries = 0; tries < 6; tries++) {
                int life = simulate(gl, {at, len}, h, false);
                if (life > bestLife) { bestLife = life; bestAt = at; bestLen = len; }
                if (life >= h) {
                    // margen: probar un poco antes
                    if (at >= 4 && simulate(gl, {at - 4, len}, h, false) >= h)
                        bestAt = at - 2;
                    break;
                }
                if (at == 0) break;
                at = std::max(0, at - 5);
            }
            if (bestLife >= h) break;
        }
        if (bestAt < 0) { nextThink = tick + 6; return; }
        pendingAt = tick + bestAt;
        pendingLen = bestLen < h ? bestLen : 0;
    }
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        auto pl = PlayLayer::get();
        if (simulating || !pl || static_cast<GJBaseGameLayer*>(pl) != this) return;
        if (!on("enabled") || !ghost[0] || m_isPlatformer) return;
        if (m_player1->m_isDead) return;
        tick++;

        if (on("bot")) {
            tainted = true;
            if (releaseLeft > 0) {
                if (--releaseLeft == 0) send(this, false);
                return;
            }
            if (pendingAt < 0 && tick >= nextThink) think(this);
            if (pendingAt >= 0 && tick >= pendingAt) {
                bool target = !holding;
                send(this, target);
                releaseLeft = target ? pendingLen : 0;
                pendingAt = -1;
                nextThink = tick + num("interval");
            }
            return;
        }
        if (pressAt >= 0 && tick >= pressAt) { pressAt = -1; send(this, true); }
        if (releaseAt >= 0 && tick >= releaseAt) { releaseAt = -1; send(this, false); }
        if (on("show-path") && tick % 8 == 0) {
            if (path) path->clear();
            simulate(this, {-1, 0}, num("lookahead"), true);
        }
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        auto pl = PlayLayer::get();
        bool mine = !ownInput && on("enabled") && button == 1 && ghost[0] &&
            pl && static_cast<GJBaseGameLayer*>(pl) == this && !m_isPlatformer;
        if (!mine) return GJBaseGameLayer::handleButton(down, button, isPlayer1);
        if (on("bot")) return;  // el bot manda

        if (down && on("assist") && !m_player1->m_isDead) {
            int h = std::min(num("lookahead"), 90), len = num("hold-length");
            holding = false;
            if (simulate(this, {0, len}, h, false) < h) {
                for (int d = 1; d <= num("max-delay"); d++) {
                    if (simulate(this, {d, len}, h, false) < h) continue;
                    pressAt = tick + d;
                    delayUsed = d;
                    tainted = true;
                    return;  // clic retenido
                }
            }
            delayUsed = 0;
        }
        if (!down && pressAt >= 0) {  // soltaste antes de que saliera
            releaseAt = tick + delayUsed;
            return;
        }
        holding = down;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

class $modify(PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        resetState();
        tainted = false;
        for (auto& g : ghost) {
            g = PlayerObject::create(1, 1, this, this, true);
            g->setVisible(false);
            m_objectLayer->addChild(g);
        }
        path = CCDrawNode::create();
        m_objectLayer->addChild(path, 1000);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (player && (player == ghost[0] || player == ghost[1])) {
            ghostDead = true;
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void resetLevel() {
        resetState();
        // Un intento nuevo sin bot vuelve a contar normal
        tainted = on("enabled") && on("bot");
        PlayLayer::resetLevel();
    }

    void levelComplete() {
        bool old = m_isTestMode;
        if (tainted) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = old;
    }

    void onQuit() {
        ghost[0] = ghost[1] = nullptr;
        path = nullptr;
        PlayLayer::onQuit();
    }
};

class $modify(GJGameLevel) {
    void savePercentage(int percent, bool practice, int clicks, int attempts, bool valid) {
        if (tainted) return;
        GJGameLevel::savePercentage(percent, practice, clicks, attempts, valid);
    }
};

// El fantasma no debe activar triggers ni gastar orbes
class $modify(EffectGameObject) {
    void triggerObject(GJBaseGameLayer* layer, int id, gd::vector<int> const* remap) {
        if (!simulating) EffectGameObject::triggerObject(layer, id, remap);
    }
};

class $modify(EnhancedGameObject) {
    void activatedByPlayer(PlayerObject* player) {
        if (!simulating) EnhancedGameObject::activatedByPlayer(player);
    }
};
