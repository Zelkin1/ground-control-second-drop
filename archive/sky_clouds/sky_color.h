#ifndef SKY_COLOR_H
#define SKY_COLOR_H

#include <stdbool.h>

#include "mod.h"

// The sky color (sky_color.c) is the light color of the cloud layer with the
// `sky_cloud_skybox_color` setting on. It is the mean color of all texels in the textures that
// the sky draw uses, with a raised saturation, and it is sampled once per map.

#define COLOR_CHANNELS 3                      // red, green, and blue

// `install_sky_texture_hook` hooks the game's texture bind (0x44eb30), which records the sky
// textures between the capture calls. Without the hook, no sky color is found.
void install_sky_texture_hook(InstallHookFunction install_hook);

// `begin_sky_texture_capture` and `end_sky_texture_capture` are called right before and after the
// sky draw. The end call reads the textures bound in between and finds the sky color. Both do
// nothing once the sky textures of the map were sampled, even if no color was found.
void begin_sky_texture_capture(void);
void end_sky_texture_capture(void);

// `find_sky_cloud_color` copies the red, green, and blue levels of the sky color, from 0 to 1,
// into `color`, and returns true. It returns false and leaves `color` unchanged while no sky
// color is known.
bool find_sky_cloud_color(float color[COLOR_CHANNELS]);

// `forget_sky_cloud_color` clears the sky color at each map load. The next sky draw then samples
// the sky textures of the new map.
void forget_sky_cloud_color(void);

#endif
