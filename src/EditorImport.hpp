#pragma once

#include <Geode/Enums.hpp>
#include <array>

class FLAlertLayer;

namespace animated_icons {

inline constexpr std::array modes{
    IconType::Cube, IconType::Ship, IconType::Ball, IconType::Ufo,
    IconType::Wave, IconType::Robot, IconType::Spider, IconType::Swing, IconType::Jetpack
};

void onEditorPopup(FLAlertLayer* popup);
void updateEditorAnimation(float dt);

}
