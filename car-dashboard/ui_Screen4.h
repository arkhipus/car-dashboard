#ifndef UI_SCREEN4_H
#define UI_SCREEN4_H

#ifdef __cplusplus
extern "C" {
#endif

void ui_Screen4_screen_init(void);
void ui_Screen4_screen_destroy(void);
extern lv_obj_t *ui_Screen4;
extern lv_obj_t *ui_elevationChart;
extern lv_chart_series_t *ui_elevationSeries;
extern lv_obj_t *ui_elevationCurrent;
extern lv_obj_t *ui_elevationDistance;
extern lv_obj_t *ui_elevationMinimum;
extern lv_obj_t *ui_elevationMaximum;
extern lv_obj_t *ui_elevationResetNotice;
extern lv_obj_t *ui_elevationResetText;

#ifdef __cplusplus
}
#endif

#endif
