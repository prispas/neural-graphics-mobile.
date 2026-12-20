#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>
#include "postfx.hpp"

using namespace geode::prelude;

$on_mod(Loaded) {
    log::info("NEURAL GRAPHICS MOBILE loaded.");
    ngm::refreshSettings();
}

// The game's frame is complete once drawScene() returns. On Android the buffer
// swap happens afterwards on the Java side, so drawing here lands on screen.
class $modify(NGMDirector, CCDirector) {
    void drawScene() {
        CCDirector::drawScene();
        ngm::render();
    }
};
