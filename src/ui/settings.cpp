/**
 * \file settings.c
 * \brief The settings dialog: appearance, output folder, concurrency, speed limit.
 */
#include <stdio.h>

#include "ui.h"
#include "cui_cpp.h"

/**
 * \brief Draw the settings dialog while s->settings_open is true.
 *
 * Fields edit s->editing; Save sets want_save_settings and closes, Cancel
 * closes without applying. The theme switch applies at once and is kept even
 * when the dialog is later cancelled.
 */
void ui_settings_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->settings_open) return;

    cui_dialog(ui, "Settings", &s->settings_open,
               .description = "Where files go, how many run at once, and the per-job speed limit.",
               .width = 460) {
        cui_column(ui, .width = CUI_FILL, .gap = 14) {
            cui_column(ui, .width = CUI_FILL, .gap = 6) {
                cui_text(ui, "Appearance", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                int mode = s->editing.theme;
                if (cui_theme_switcher(ui, &mode, true)) {
                    s->editing.theme = mode;
                    jobs_set_theme(mode);
                }
            }

            cui_input(ui, "settings-out-dir", s->editing.out_dir,
                      sizeof s->editing.out_dir, .label = "Output folder",
                      .placeholder = "~/Downloads", .width = CUI_FILL);

            double concurrency = s->editing.concurrency;
            cui_number(ui, "settings-concurrency", &concurrency, 1, 8,
                       .label = "Jobs at once", .step = 1, .decimals = 0);
            s->editing.concurrency = (int)concurrency;

            float limit = (float)(s->editing.limit_bps / 1e6);
            cui_slider(ui, "Speed limit per job", &limit, 0, 50, .step = 1,
                       .show_value = true, .format = "%.0f MB/s", .width = CUI_FILL);
            s->editing.limit_bps = limit < 0.5f ? 0 : (double)limit * 1e6;
        }

        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel")) s->settings_open = false;
            if (cui_button(ui, "Save", .variant = CUI_BUTTON_PRIMARY)) {
                s->want_save_settings = true;
                s->settings_open = false;
            }
        }
    }
}
