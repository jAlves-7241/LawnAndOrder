#pragma once
#include "UIScreen.h"
#include "UITypes.h"
#include "../config.h"

// ─────────────────────────────────────────────────────────
// ScreenInfo - Read-only 4-line panel
// ─────────────────────────────────────────────────────────
class ScreenInfo : public UIScreen {
public:
    void setup(const char* l0, const char* l1, const char* l2, const char* l3,
               MenuID backMenu, UIScreen* backScreen = nullptr);

    void onEnter(UI& ui) override;
    void handleRotation(UI& ui, int8_t dir) override;
    void handleClick(UI& ui) override;
    void render(UI& ui) override;

private:
    UNIT_TEST_FRIEND
    char _rows[4][LCD_COLS + 1] = {};
    MenuID _backMenu = MenuID::MAIN;
    UIScreen* _backScreen = nullptr;
    uint32_t _enterMs = 0;
};

// ─────────────────────────────────────────────────────────
// ScreenConfirm - Yes/No prompt with side-effect execution
// ─────────────────────────────────────────────────────────
class ScreenConfirm : public UIScreen {
public:
    void setup(const char* l1, const char* l2, MenuID backMenu, const ConfirmAction& action);
    void refreshZoneName(UI& ui);

    void onEnter(UI& ui) override;
    void update(UI& ui) override;
    void handleRotation(UI& ui, int8_t dir) override;
    void handleClick(UI& ui) override;
    void render(UI& ui) override;

private:
    UNIT_TEST_FRIEND
    char _rows[4][LCD_COLS + 1] = {};
    MenuID _backMenu = MenuID::MAIN;
    ConfirmAction _action = ConfirmAction::none();
    bool _selectionOk = false;
    uint32_t _enterMs = 0;
};

// ─────────────────────────────────────────────────────────
// ScreenDone - Execution feedback
// ─────────────────────────────────────────────────────────
class ScreenDone : public UIScreen {
public:
    void setup(const char* l1, const char* l2, MenuID back = MenuID::MAIN);

    void onEnter(UI& ui) override;
    void handleRotation(UI& ui, int8_t dir) override;
    void handleClick(UI& ui) override;
    void render(UI& ui) override;

private:
    UNIT_TEST_FRIEND
    char _rows[4][LCD_COLS + 1] = {};
    MenuID _backMenu = MenuID::MAIN; // inherited dynamically based on previous state
    uint32_t _enterMs = 0;
};
