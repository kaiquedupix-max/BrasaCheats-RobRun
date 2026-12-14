#ifndef RR_WEAPON_ICONS_H
#define RR_WEAPON_ICONS_H

#ifdef __cplusplus
extern "C" {
#endif

int rr_weapon_icons_init(void);
void rr_weapon_icons_shutdown(void);
int rr_weapon_icon_find(const char* weapon_name);
float rr_weapon_icon_aspect(int index);
int rr_weapon_icon_pixels(int index, const unsigned char** rgba,
                           int* width, int* height);

#ifdef __cplusplus
}
#endif

#endif
