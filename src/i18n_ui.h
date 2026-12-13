#pragma once

// ---------------------------------------------------------
// SECÇÃO 1: Interface Gráfica (Ecrã LCD)
// ---------------------------------------------------------

#if defined(LANG_UI_PT) && defined(LANG_UI_EN)
#error "Define only one of LANG_UI_PT or LANG_UI_EN"
#endif

#if !defined(LANG_UI_PT) && !defined(LANG_UI_EN)
#define LANG_UI_EN // Default fallback
#endif

#if defined(LANG_UI_EN)
#include "i18n/ui_en.h"
#elif defined(LANG_UI_PT)
#include "i18n/ui_pt.h"
#endif
