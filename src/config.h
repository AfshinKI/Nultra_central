// Applied consistently to all C translation units, including ST's stack config.
#include "app_conf.h"
#undef CFG_BLE_CONTROLLER_SCAN_ENABLED
#define CFG_BLE_CONTROLLER_SCAN_ENABLED 1U
#undef CFG_LED_SUPPORTED
#define CFG_LED_SUPPORTED 0
#undef CFG_BUTTON_SUPPORTED
#define CFG_BUTTON_SUPPORTED 0
