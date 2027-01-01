// sysmenu.c: About's text, with the generator named only where one is fitted
#include <stdio.h>
#include <string.h>

#include "beep.h"
#include "board.h"
#include "clock.h"
#include "gen.h"
#include "loader_mgr.h"
#include "modes.h"
#include "powermgr.h"
#include "scheme.h"
#include "settings.h"
#include "sysmenu.h"
#include "ui/widgets.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static bool present;
bool gen_present(void) { return present; }
uint32_t board_millis(void) { return 0; }
uint32_t clock_local_now(uint32_t now) { return now; }
bool clock_now_text(char out[CLOCK_NOW_TEXT], uint32_t now) { return (void)out, (void)now, false; }
void loader_mgr_about(char *out, unsigned size) { snprintf(out, size, "Loader V29 A, V29 B"); }

// Not reached by About
int powermgr_brightness(void) { return 0; }
int powermgr_dim(void) { return 0; }
int powermgr_autooff(void) { return 0; }
int powermgr_wake(void) { return 0; }
void powermgr_set_brightness(int v) { (void)v; }
void powermgr_set_dim(int v) { (void)v; }
void powermgr_set_autooff(int v) { (void)v; }
void powermgr_set_wake(int v) { (void)v; }
bool beep_enabled(void) { return false; }
void beep_set(bool on) { (void)on; }
bool scheme_contrast(void) { return false; }
void scheme_set_contrast(bool on) { (void)on; }
uint16_t modes_palette_cd(void) { return 0; }
void modes_send_palette(uint16_t cd) { (void)cd; }
void settings_defaults(void) {}
void ui_msgbox(const char *title, const char *text, uint8_t accent) { (void)title, (void)text, (void)accent; }
void ui_softkeys(const ui_key_t k[4], int y, int h, int pressed) { (void)k, (void)y, (void)h, (void)pressed; }

int main(void) {
    sysmenu_init("0.26.0");
    present = true;
    CHECK(!strcmp(sysmenu_about(), "FreeHDS 0.26.0\nLoader V29 A, V29 B\nScope, meter, generator\nGPL-3.0, no warranty\nNo date or time set"));
    present = false;  // an HDS272 without the S (issue #22)
    CHECK(!strcmp(sysmenu_about(), "FreeHDS 0.26.0\nLoader V29 A, V29 B\nScope, meter\nGPL-3.0, no warranty\nNo date or time set"));
    if (!fails) printf("sysmenu: ok\n");
    return fails != 0;
}
