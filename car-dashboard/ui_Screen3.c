#include "ui.h"

lv_obj_t * ui_Screen3 = NULL;
lv_obj_t * ui_compassDial = NULL;
lv_obj_t * ui_compassPlane = NULL;
lv_obj_t * ui_compassHeading = NULL;
lv_obj_t * ui_compassStatus = NULL;

void ui_Screen3_screen_init(void)
{
    ui_Screen3 = lv_obj_create(NULL);
    lv_obj_clear_flag(ui_Screen3, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_Screen3, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_Screen3, LV_OPA_COVER, LV_PART_MAIN);

    ui_compassDial = lv_img_create(ui_Screen3);
    lv_img_set_src(ui_compassDial, &ui_img_gauge_png);
    lv_obj_set_align(ui_compassDial, LV_ALIGN_CENTER);
    lv_obj_clear_flag(ui_compassDial, LV_OBJ_FLAG_SCROLLABLE);
    lv_img_set_pivot(ui_compassDial, 119, 119);

    ui_compassPlane = lv_img_create(ui_Screen3);
    lv_img_set_src(ui_compassPlane, &ui_img_plane_png);
    lv_obj_set_align(ui_compassPlane, LV_ALIGN_CENTER);
    lv_obj_clear_flag(ui_compassPlane, LV_OBJ_FLAG_SCROLLABLE);

    ui_compassHeading = lv_label_create(ui_Screen3);
    lv_obj_set_y(ui_compassHeading, -43);
    lv_obj_set_align(ui_compassHeading, LV_ALIGN_CENTER);
    lv_label_set_text(ui_compassHeading, "---");
    lv_obj_set_style_text_color(ui_compassHeading, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(ui_compassHeading, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_compassHeading, &ui_font_Font1, LV_PART_MAIN);

    ui_compassStatus = lv_label_create(ui_Screen3);
    lv_obj_set_align(ui_compassStatus, LV_ALIGN_CENTER);
    lv_label_set_text(ui_compassStatus, "NO QMC5883L");
    lv_obj_set_style_bg_color(ui_compassStatus, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_compassStatus, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ui_compassStatus, 5, LV_PART_MAIN);
    lv_obj_set_style_text_color(ui_compassStatus, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(ui_compassStatus, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_compassStatus, LV_FONT_DEFAULT, LV_PART_MAIN);
}

void ui_Screen3_screen_destroy(void)
{
    if (ui_Screen3) lv_obj_del(ui_Screen3);

    ui_Screen3 = NULL;
    ui_compassDial = NULL;
    ui_compassPlane = NULL;
    ui_compassHeading = NULL;
    ui_compassStatus = NULL;
}
