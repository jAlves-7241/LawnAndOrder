#pragma once
#include <stdint.h>
#include <stddef.h>
#include "UITypes.h"

struct HistoryEntry;

// ─────────────────────────────────────────────────────────
// MenuItem
// ─────────────────────────────────────────────────────────
struct MenuItem {
    char       label[21]; // 20 LCD chars + \0
    MenuAction action;
};

class MenuBuilder {
public:
    static const uint8_t MAX_ITEMS = 12;
    static void build(MenuID mid, MenuItem* items, uint8_t& itemCount);

    // Utilities moved from UI
    static const char* modeName(uint8_t m);
    static const char* monthAbbrev(uint8_t month);
    static void modeHours(uint8_t m, char* dest, size_t maxLen);
    static uint32_t historyEntryKey(const HistoryEntry& e);

private:
    static void _addItem(MenuItem* items, uint8_t& count, const char* label, const MenuAction& action);
    static void _addCustomItems(MenuItem* items, uint8_t& count);
    static void _addZoneCfgItems(MenuItem* items, uint8_t& count);
    static void _buildHistoryMenu(MenuItem* items, uint8_t& count);
    static void _buildAdvancedMenu(MenuItem* items, uint8_t& count);
    static void _buildTestsMenu(MenuItem* items, uint8_t& count);
    static void _buildBacklightMenu(MenuItem* items, uint8_t& count);
};
