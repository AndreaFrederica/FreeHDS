// selfcal_ui.c: two prompts on a model with the generator; the zero step alone, without a word of Gen Out, on one without
#include <stdio.h>
#include <string.h>

#include "gen.h"
#include "keys.h"
#include "scope.h"
#include "scope_ui.h"
#include "selfcal_ui.h"
#include "ui/widgets.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("line %d (generator %d): %s\n", __LINE__, present, #c); fails++; } } while (0)

static bool present, refuse;
static const char *title = "", *text = "";
static int starts;
static enum selfcal_step step;
static enum selfcal_state state;
static struct ilv_cal trims;
static struct selfcal_report report;

bool gen_present(void) { return present; }
void scope_ui_msg(const char *t, const char *s, const ui_key_t *k) { title = t, text = s, (void)k; }
void scope_ui_msg_close(void) { title = text = ""; }
void scope_ui_toast(const char *s, uint32_t now) { (void)s, (void)now; }
void scope_ui_toast_clear(void) {}
const struct ilv_cal *scope_ilv(void) { return &trims; }
const char *scope_range_name(int r) { return (void)r, "1V"; }
uint32_t scope_range_mv(int r) { return (void)r, 1000; }
float scope_dac_per_count(int ch, int r) { return (void)ch, (void)r, 37.6f; }
bool selfcal_start(enum selfcal_step s, uint32_t now) { return (void)now, step = s, starts++, !refuse; }
enum selfcal_state selfcal_state(void) { return state; }
enum selfcal_step selfcal_step_now(void) { return step; }
const char *selfcal_message(void) { return "why"; }
const struct selfcal_report *selfcal_report(void) { return &report; }
void selfcal_reset_trims(void) {}
long selfcal_offset_uv(int dac, float per, unsigned mv) { return (void)dac, (void)per, (void)mv, 0; }
char *ui_fmt_fixed(char *out, int32_t v, uint8_t dec) { return (void)v, (void)dec, strcpy(out, "0"); }

static void zero_done(enum selfcal_state end) {  // the zero step from its prompt, to this end
    selfcal_ui_ask();
    starts = 0;
    selfcal_ui_key(KEY_F1, 0);
    CHECK(starts == 1 && step == SELFCAL_ZERO && !selfcal_ui_shown());
    state = end;
    selfcal_ui_finished(0);
}

static void both(void) {  // the same on every model
    selfcal_ui_ask();
    selfcal_ui_key(KEY_BACK, 0);
    CHECK(!selfcal_ui_shown() && !*title);
    zero_done(SELFCAL_FAILED);
    CHECK(!strcmp(title, "Self calibration stopped") && !strcmp(text, "why"));
    selfcal_ui_key(KEY_BACK, 0);
    refuse = true;
    selfcal_ui_ask();
    selfcal_ui_key(KEY_F1, 0);
    CHECK(!strcmp(title, "Self calibration stopped"));
    refuse = false;
    selfcal_ui_key(KEY_BACK, 0);
    CHECK(!selfcal_ui_shown());
}

int main(void) {
    present = true;
    both();
    selfcal_ui_ask();
    CHECK(!strcmp(title, "Self calibration 1/2") && strstr(text, "Gen Out"));
    selfcal_ui_key(KEY_F2, 0);
    CHECK(!strcmp(title, "Self calibration 2/2"));
    zero_done(SELFCAL_DONE);
    CHECK(!strcmp(title, "Self calibration 2/2") && strstr(text, "Gen Out to CH1"));
    selfcal_ui_key(KEY_F1, 0);
    CHECK(starts == 2 && step == SELFCAL_IMAGE);
    selfcal_ui_finished(0);
    CHECK(!strcmp(title, "Trim results"));

    present = false;  // an HDS272 without the S (issue #22)
    both();
    selfcal_ui_ask();
    CHECK(!strcmp(title, "Self calibration") && *text && !strstr(text, "Gen"));
    selfcal_ui_key(KEY_F2, 0);
    CHECK(!strcmp(title, "Trim results"));
    zero_done(SELFCAL_DONE);
    CHECK(!strcmp(title, "Trim results") && starts == 1);
    selfcal_ui_key(KEY_BACK, 0);
    CHECK(!selfcal_ui_shown());

    if (!fails) printf("selfcal_ui: ok\n");
    return fails != 0;
}
