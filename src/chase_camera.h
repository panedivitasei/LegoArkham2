#pragma once

namespace chasecam {

// Each human player has an independent orbit; mouse look belongs to player one.
bool SurfaceDirection(int character, short angle, const float* normal, float* result);
// True while the mod's camera, not the game's, is the one following this player's character.
bool Active(int character);
int MouseSensitivity();
void SetMouseSensitivity(int percent);
void SetGamepadSensitivity(int percent);

void Install(bool startEnabled, int distancePercent, bool mouse, int mouseSensitivityPercent, bool invertY,
             bool wallCollision);

}  // namespace chasecam
