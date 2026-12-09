#include "helpers/InputHelper.h"
#if HK_PLATFORM_SWITCH2
# include "src/s2/S2.h"
#endif

#include "custom/nn/hid_custom.h"

#include "menu/Menu.h"

static const char* styleNames[] = {
    "Pro Controller",
    "Joy-Con controller in handheld mode",
    "Joy-Con controller in dual mode",
    "Joy-Con left controller in single mode",
    "Joy-Con right controller in single mode",
    "GameCube controller",
    "Poké Ball Plus controller",
    "NES/Famicom controller",
    "NES/Famicom controller in handheld mode",
    "SNES controller",
    "N64 controller",
    "Sega Genesis controller",
    "generic external controller",
    "generic controller",
};

nn::hid::NpadBaseState InputHelper::prevControllerState {};
nn::hid::NpadBaseState InputHelper::curControllerState {};

nn::hid::KeyboardState InputHelper::curKeyboardState {};
nn::hid::KeyboardState InputHelper::prevKeyboardState {};

nn::hid::MouseState InputHelper::curMouseState {};
nn::hid::MouseState InputHelper::prevMouseState {};

nn::hid::TouchScreenState<1> InputHelper::curTouchState {};
nn::hid::TouchScreenState<1> InputHelper::prevTouchState {};

ulong InputHelper::selectedPort = -1;
bool InputHelper::isReadInput = true;
bool InputHelper::toggleInput = false;
bool InputHelper::disableMouse = false;

const char* getStyleName(nn::hid::NpadStyleSet style) {
    s32 index = -1;

    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleFullKey)) {
        index = 0;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleHandheld)) {
        index = 1;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyDual)) {
        index = 2;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyLeft)) {
        index = 3;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyRight)) {
        index = 4;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleSystemExt)) {
        index = 12;
    }
    if (style.Test((int)nn::hid::NpadStyleTag::NpadStyleSystem)) {
        index = 13;
    }

    if (index != -1) {
        return styleNames[index];
    } else {
        return "Unknown";
    }
}

void InputHelper::initKBM() {
#if !HK_PLATFORM_SWITCH2 // SMO 1.4.1 does not export InitializeKeyboard: no keyboard on Switch 2
    nn::hid::InitializeKeyboard();
#endif
#if !HK_PLATFORM_SWITCH2 || BTT_S2_MOUSE // Switch 2: bisect switch S2_MOUSE (console freeze investigation)
    nn::hid::InitializeMouse();
#endif
#if HK_PLATFORM_SWITCH2 && BTT_S2_MOUSE
    btt::s2::initJoyConMouse(); // Joy-Con 2 mouse mode
#endif
}

#if HK_PLATFORM_SWITCH2
// Handheld Joy-Con report on the handheld id (0x20), not on player 1: read whichever one has a controller.
static ulong pickPort(ulong preferred) {
    const ulong ports[] = { preferred, 0x20, 0 };
    for (ulong port : ports) {
        if (port != ulong(-1) && !nn::hid::GetNpadStyleSet(port).IsAllOff()) return port;
    }
    return preferred;
}
#endif

void InputHelper::updatePadState() {
    prevControllerState = curControllerState;
#if HK_PLATFORM_SWITCH2
    tryGetContState(&curControllerState, pickPort(selectedPort));
#else
    tryGetContState(&curControllerState, selectedPort);
#endif

#if !HK_PLATFORM_SWITCH2 // keyboard is never initialized on Switch 2 (see initKBM)
    prevKeyboardState = curKeyboardState;
    nn::hid::GetKeyboardState(&curKeyboardState);
#endif

    prevMouseState = curMouseState;
#if !HK_PLATFORM_SWITCH2 || BTT_S2_MOUSE
    nn::hid::GetMouseState(&curMouseState);
#endif
#if HK_PLATFORM_SWITCH2 && BTT_S2_MOUSE
    // no USB/Bluetooth mouse: a Joy-Con 2 in mouse mode, if any
    if (!curMouseState.mAttributes.Test((int)nn::hid::MouseAttribute::IsConnected))
        btt::s2::readJoyConMouse(&curMouseState);
#endif

    prevTouchState = curTouchState;
    nn::hid::GetTouchScreenState(&curTouchState);

    if (isHoldR() && isHoldZR() && isPressL() && btt::Menu::instance()->mIsEnabledMenu) {
        toggleInput = !toggleInput;
    }
}

#if HK_PLATFORM_SWITCH2
bool InputHelper::readPlayerState(nn::hid::NpadBaseState* state, int player) {
    return tryGetContState(state, player == 0 ? pickPort(0) : ulong(player));
}
#endif

bool InputHelper::tryGetContState(nn::hid::NpadBaseState* state, ulong port) {
    nn::hid::NpadStyleSet styleSet = nn::hid::GetNpadStyleSet(port);
    isReadInput = true;
    bool result = true;

    if (styleSet.Test((int)nn::hid::NpadStyleTag::NpadStyleFullKey)) {
        nn::hid::GetNpadState((nn::hid::NpadFullKeyState*)state, port);
    } else if (styleSet.Test((int)nn::hid::NpadStyleTag::NpadStyleHandheld)) {
        nn::hid::GetNpadState((nn::hid::NpadHandheldState*)state, port);
    } else if (styleSet.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyDual)) {
        nn::hid::GetNpadState((nn::hid::NpadJoyDualState*)state, port);
    } else if (styleSet.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyLeft)) {
        nn::hid::GetNpadState((nn::hid::NpadJoyLeftState*)state, port);
    } else if (styleSet.Test((int)nn::hid::NpadStyleTag::NpadStyleJoyRight)) {
        nn::hid::GetNpadState((nn::hid::NpadJoyRightState*)state, port);
    } else {
        result = false;
    }

    isReadInput = false;

    return result;
}

bool InputHelper::isButtonHold(nn::hid::NpadButton button) {
    return curControllerState.mButtons.Test((int)button);
}

bool InputHelper::isButtonPress(nn::hid::NpadButton button) {
    return curControllerState.mButtons.Test((int)button) && !prevControllerState.mButtons.Test((int)button);
}

bool InputHelper::isButtonRelease(nn::hid::NpadButton button) {
    return !curControllerState.mButtons.Test((int)button) && prevControllerState.mButtons.Test((int)button);
}

bool InputHelper::isKeyHold(nn::hid::KeyboardKey key) {
    return curKeyboardState.mKeys.Test((int)key);
}

bool InputHelper::isKeyPress(nn::hid::KeyboardKey key) {
    return curKeyboardState.mKeys.Test((int)key) && !prevKeyboardState.mKeys.Test((int)key);
}

bool InputHelper::isKeyRelease(nn::hid::KeyboardKey key) {
    return !curKeyboardState.mKeys.Test((int)key) && prevKeyboardState.mKeys.Test((int)key);
}

bool InputHelper::isModifierActive(nn::hid::KeyboardModifier modifier) {
    return curKeyboardState.mModifiers.Test((int)modifier);
}

bool InputHelper::isMouseHold(nn::hid::MouseButton button) {
    return curMouseState.mButtons.Test((int)button);
}

bool InputHelper::isMousePress(nn::hid::MouseButton button) {
    return curMouseState.mButtons.Test((int)button) && !prevMouseState.mButtons.Test((int)button);
}

bool InputHelper::isMouseRelease(nn::hid::MouseButton button) {
    return !curMouseState.mButtons.Test((int)button) && prevMouseState.mButtons.Test((int)button);
}

bool InputHelper::isMouseConnected() {
    if (!disableMouse)
        return curMouseState.mAttributes.Test((int)nn::hid::MouseAttribute::IsConnected);
    else
        return false;
}

void InputHelper::getMouseCoords(float* x, float* y) {
    *x = curMouseState.mX;
    *y = curMouseState.mY;
}

void InputHelper::getScrollDelta(float* x, float* y) {
    *x = curMouseState.mWheelDeltaX;
    *y = curMouseState.mWheelDeltaY;
}

bool InputHelper::getTouchCoords(s32* x, s32* y) {
    if (curTouchState.mCount > 0) {
        *x = curTouchState.mTouches[0].mX;
        *y = curTouchState.mTouches[0].mY;
        return true;
    }
    return false;
}

bool InputHelper::isHoldTouch() {
    return curTouchState.mCount > 0;
}

bool InputHelper::isPressTouch() {
    return curTouchState.mCount > 0 && prevTouchState.mCount == 0;
}

bool InputHelper::isReleaseTouch() {
    return curTouchState.mCount == 0 && prevTouchState.mCount > 0;
}
