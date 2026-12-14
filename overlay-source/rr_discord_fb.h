#ifndef RR_DISCORD_FB_H
#define RR_DISCORD_FB_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int rr_discord_fb_publish(uint32_t pid, const void* bgra_premultiplied,
                          uint32_t width, uint32_t height, size_t row_pitch);
void rr_discord_fb_disconnect(void);
int rr_discord_fb_connected(void);

#ifdef __cplusplus
}
#endif

#endif
