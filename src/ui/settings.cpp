/**
 * \file settings.c
 * \brief The settings dialog: appearance, output folder, concurrency, speed limit.
 */
#include <stdio.h>

#include "ui.h"
#include "cui_cpp.h"
#include "tokens.h"

namespace tok = ui_tokens;

/**
 * \brief Draw the settings dialog while s->settings.open is true.
 *
 * Fields edit s->settings.editing; Save sets want_save_settings and closes, Cancel
 * closes without applying. The theme switch applies at once and is kept even
 * when the dialog is later cancelled.
 */
void ui_settings_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->settings.open) return;

    cui_dialog(ui, "Settings", &s->settings.open,
               .description = "Where files go, how many run at once, and the per-job speed limit.",
               .width = 480) {
        cui_column(ui, .width = CUI_FILL, .gap = tok::space_4) {
            cui_column(ui, .width = CUI_FILL, .gap = tok::space_2) {
                cui_text(ui, "Appearance", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                int mode = s->settings.editing.theme;
                if (cui_theme_switcher(ui, &mode, true)) {
                    s->settings.editing.theme = mode;
                    jobs_set_theme(mode);
                }
            }

            cui_input(ui, "settings-out-dir", s->settings.editing.out_dir,
                      sizeof s->settings.editing.out_dir, .label = "Output folder",
                      .placeholder = "~/Downloads", .width = CUI_FILL);

            double concurrency = s->settings.editing.concurrency;
            cui_number(ui, "settings-concurrency", &concurrency, 1, 8,
                       .label = "Jobs at once", .step = 1, .decimals = 0);
            s->settings.editing.concurrency = (int)concurrency;

            float limit = (float)(s->settings.editing.limit_bps / 1e6);
            cui_slider(ui, "Speed limit per job", &limit, 0, 50, .step = 1,
                       .show_value = true, .format = "%.0f MB/s", .width = CUI_FILL);
            s->settings.editing.limit_bps = limit < 0.5f ? 0 : (double)limit * 1e6;
        }

        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST))
                s->settings.open = false;
            if (cui_button(ui, "Save", .variant = CUI_BUTTON_PRIMARY)) {
                s->settings.want_save = true;
                s->settings.open = false;
            }
        }
    }
}
