#include "ui.h"

lv_obj_t *ui_Screen4 = NULL;
lv_obj_t *ui_elevationChart = NULL;
lv_chart_series_t *ui_elevationSeries = NULL;
lv_obj_t *ui_elevationCurrent = NULL;
lv_obj_t *ui_elevationDistance = NULL;
lv_obj_t *ui_elevationMinimum = NULL;
lv_obj_t *ui_elevationMaximum = NULL;
lv_obj_t *ui_elevationResetNotice = NULL;
lv_obj_t *ui_elevationResetText = NULL;

static lv_obj_t *createElevationLabel(lv_obj_t *parent, int16_t x, int16_t y,
                                      int16_t width, int16_t height,
                                      const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, width, height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    return label;
}

void ui_Screen4_screen_init(void)
{
    ui_Screen4 = lv_obj_create(NULL);
    lv_obj_clear_flag(ui_Screen4, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_Screen4, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_Screen4, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *background = lv_img_create(ui_Screen4);
    lv_img_set_src(background, &ui_img_elevation_screen_png);
    lv_obj_center(background);
    lv_obj_clear_flag(background, LV_OBJ_FLAG_SCROLLABLE);

    ui_elevationCurrent = createElevationLabel(ui_Screen4, 8, 61, 224, 32,
                                               &lv_font_montserrat_24);
    lv_label_set_text(ui_elevationCurrent, "--- ft");

    ui_elevationChart = lv_chart_create(ui_Screen4);
    lv_obj_set_pos(ui_elevationChart, 27, 94);
    lv_obj_set_size(ui_elevationChart, 185, 59);
    lv_chart_set_type(ui_elevationChart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ui_elevationChart, 2);
    lv_chart_set_div_line_count(ui_elevationChart, 0, 0);
    lv_chart_set_range(ui_elevationChart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_update_mode(ui_elevationChart, LV_CHART_UPDATE_MODE_CIRCULAR);
    lv_obj_set_style_bg_opa(ui_elevationChart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(ui_elevationChart, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ui_elevationChart, 0, LV_PART_MAIN);
    lv_obj_set_style_line_width(ui_elevationChart, 2, LV_PART_ITEMS);
    lv_obj_set_style_line_color(ui_elevationChart, lv_color_hex(0xD0D0D0), LV_PART_ITEMS);
    lv_obj_set_style_line_opa(ui_elevationChart, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_size(ui_elevationChart, 3, LV_PART_INDICATOR);
    ui_elevationSeries = lv_chart_add_series(ui_elevationChart,
                                             lv_color_hex(0xE0E0E0),
                                             LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_value_by_id(ui_elevationChart, ui_elevationSeries, 0, LV_CHART_POINT_NONE);
    lv_chart_set_value_by_id(ui_elevationChart, ui_elevationSeries, 1, LV_CHART_POINT_NONE);
    lv_chart_refresh(ui_elevationChart);

    ui_elevationDistance = createElevationLabel(ui_Screen4, 156, 139, 54, 12,
                                                &lv_font_montserrat_10);
    lv_label_set_text(ui_elevationDistance, "0.0 mi");

    ui_elevationMinimum = createElevationLabel(ui_Screen4, 20, 195, 100, 22,
                                               &lv_font_montserrat_18);
    lv_label_set_text(ui_elevationMinimum, "-- ft");

    ui_elevationMaximum = createElevationLabel(ui_Screen4, 120, 195, 100, 22,
                                               &lv_font_montserrat_18);
    lv_label_set_text(ui_elevationMaximum, "-- ft");

    ui_elevationResetNotice = lv_obj_create(ui_Screen4);
    lv_obj_set_pos(ui_elevationResetNotice, 45, 108);
    lv_obj_set_size(ui_elevationResetNotice, 150, 30);
    lv_obj_clear_flag(ui_elevationResetNotice, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(ui_elevationResetNotice, lv_color_hex(0x080808), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui_elevationResetNotice, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(ui_elevationResetNotice, lv_color_hex(0xB0B0B0), LV_PART_MAIN);
    lv_obj_set_style_border_width(ui_elevationResetNotice, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(ui_elevationResetNotice, 5, LV_PART_MAIN);
    ui_elevationResetText = lv_label_create(ui_elevationResetNotice);
    lv_label_set_text(ui_elevationResetText, "TRIP RESET");
    lv_obj_center(ui_elevationResetText);
    lv_obj_set_style_text_color(ui_elevationResetText, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(ui_elevationResetText, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(ui_elevationResetText, LV_FONT_DEFAULT, LV_PART_MAIN);
    lv_obj_add_flag(ui_elevationResetNotice, LV_OBJ_FLAG_HIDDEN);
}

void ui_Screen4_screen_destroy(void)
{
    if (ui_Screen4)
        lv_obj_del(ui_Screen4);

    ui_Screen4 = NULL;
    ui_elevationChart = NULL;
    ui_elevationSeries = NULL;
    ui_elevationCurrent = NULL;
    ui_elevationDistance = NULL;
    ui_elevationMinimum = NULL;
    ui_elevationMaximum = NULL;
    ui_elevationResetNotice = NULL;
    ui_elevationResetText = NULL;
}
