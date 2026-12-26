#ifndef UI_SCREEN3_H
#define UI_SCREEN3_H

#ifdef __cplusplus
extern "C" {
#endif

extern void ui_Screen3_screen_init(void);
extern void ui_Screen3_screen_destroy(void);
extern lv_obj_t * ui_Screen3;
extern lv_obj_t * ui_compassDial;
extern lv_obj_t * ui_compassPlane;
extern lv_obj_t * ui_compassHeading;
extern lv_obj_t * ui_compassStatus;

#ifdef __cplusplus
}
#endif

#endif
