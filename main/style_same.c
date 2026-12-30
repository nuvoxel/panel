// The screens set their colors and sizes on every refresh, mostly to what they already are.
// LVGL redraws an object for each such call, the whole screen when it is the background: twice
// a second on an idle Panel. A style set to the value it has is therefore left alone. Takes the
// place of LVGL's function at link time (-Wl,--wrap, see CMakeLists.txt).
#include <string.h>
#include "lvgl.h"

void __real_lv_obj_set_local_style_prop(lv_obj_t *obj, lv_style_prop_t prop, lv_style_value_t value, lv_style_selector_t sel);
void __wrap_lv_obj_set_local_style_prop(lv_obj_t *obj, lv_style_prop_t prop, lv_style_value_t value, lv_style_selector_t sel)
{
    lv_style_value_t is;
    memset(&is, 0, sizeof(is));
    if (lv_obj_get_local_style_prop(obj, prop, &is, sel) == LV_STYLE_RES_FOUND && !memcmp(&is, &value, sizeof(is))) return;
    __real_lv_obj_set_local_style_prop(obj, prop, value, sel);
}
