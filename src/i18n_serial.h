#pragma once

// ---------------------------------------------------------
// SECÇÃO 2: Logs do Sistema e Terminal (Serial)
// ---------------------------------------------------------

#if defined(LANG_SERIAL_PT) && defined(LANG_SERIAL_EN)
#error "Define only one of LANG_SERIAL_PT or LANG_SERIAL_EN"
#endif

#if !defined(LANG_SERIAL_PT) && !defined(LANG_SERIAL_EN)
#define LANG_SERIAL_EN // Default fallback
#endif

#if defined(LANG_SERIAL_EN)
#include "i18n/serial_en.h"
#elif defined(LANG_SERIAL_PT)
#include "i18n/serial_pt.h"
#endif
