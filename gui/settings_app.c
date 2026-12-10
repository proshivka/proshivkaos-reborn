/* gui/settings_app.c */
#include "settings_app.h"

void settings_app_init(settings_app_t *app, const gui_window_t *win, uint8_t *desktop_bg) {
    gconsole_init(&app->console, win, GFX_BLACK, GFX_LIGHT_GREY);
    app->desktop_bg = desktop_bg;

    gconsole_write(&app->console, "НАСТРОЙКИ");
    gconsole_write(&app->console, "\n\nТЕМА:");
    gconsole_write(&app->console, "\nL СВЕТЛАЯ  D ТЁМНАЯ");
    gconsole_write(&app->console, "\nN WIN11    M WIN11 ТЁМН.");
    gconsole_write(&app->console, "\n\nФОН:");
    gconsole_write(&app->console, "\nW ОБОИ");
    gconsole_write(&app->console, "\n1 БИРЮЗ. 2 ЗЕЛЁН.");
    gconsole_write(&app->console, "\n3 СИНИЙ  4 СЕРЫЙ");
    gconsole_write(&app->console, "\n\nРАЗРЕШЕНИЕ:");
    gconsole_write(&app->console, "\nA 320x200  B 640x480");
    gconsole_write(&app->console, "\nC 800x600  E 1440x900");
    gconsole_write(&app->console, "\nF 1920x1080");
    gconsole_write(&app->console, "\n\nМАСШТАБ:");
    gconsole_write(&app->console, "\n5 1X  6 2X  7 3X");
}

int settings_app_handle_char(settings_app_t *app, char c) {
    uint8_t new_color;
    switch (c) {
        case 'l': case 'L': return SETTINGS_THEME_LIGHT;
        case 'd': case 'D': return SETTINGS_THEME_DARK;
        case 'n': case 'N': return SETTINGS_THEME_WIN11;
        case 'm': case 'M': return SETTINGS_THEME_WIN11_DARK;

        case 'w': case 'W': return SETTINGS_WALLPAPER;

        case '1': new_color = GFX_CYAN;       break;
        case '2': new_color = GFX_GREEN;      break;
        case '3': new_color = GFX_LIGHT_BLUE; break;
        case '4': new_color = GFX_DARK_GREY;  break;

        case 'a': case 'A': return SETTINGS_RES_320x200;
        case 'b': case 'B': return SETTINGS_RES_640x480;
        case 'c': case 'C': return SETTINGS_RES_800x600;
        case 'e': case 'E': return SETTINGS_RES_1440x900;
        case 'f': case 'F': return SETTINGS_RES_1920x1080;

        case '5': return SETTINGS_SCALE_1;
        case '6': return SETTINGS_SCALE_2;
        case '7': return SETTINGS_SCALE_3;

        default: return SETTINGS_NOTHING;
    }

    *app->desktop_bg = new_color;
    return SETTINGS_COLOR_CHANGED;
}
