#ifndef GC_MARKERS_H
#define GC_MARKERS_H

// Ring markers on the ground (gc_markers.c), drawn with the game's order marker.

// `gc_load_game_texture` returns the game texture of the image file `file_name`, or NULL when it
// cannot be loaded. The game frees all textures at a renderer reset, such as a mission load, and
// a texture kept from before would then be invalid.
void *gc_load_game_texture(const char *file_name);
// `gc_build_ground_ring` creates a dotted ring marker of `radius_meters` on the game heap. The
// ring is never freed; callers keep it and draw it again in later frames.
void *gc_build_ground_ring(float radius_meters);
// `gc_draw_ground_ring` draws `ring` with `texture` around the map point (`x`, `y`) in this frame.
// Each ring can be drawn only once per frame: the game queues pointers to the ring lines, and a
// second draw would change them.
void gc_draw_ground_ring(void *ring, float x, float y, void *texture);
// `gc_build_ground_outline` creates a dotted outline marker on the game heap: a closed line
// through as many points as a ring of `radius_meters` has segments. The outline does not turn,
// and its points lie on a 1 m circle until `gc_set_ground_outline_point` moves them. It is never
// freed and is drawn with `gc_draw_ground_ring`.
void *gc_build_ground_outline(float radius_meters);
// `gc_get_ground_outline_point_count` returns the number of points in `outline`.
int gc_get_ground_outline_point_count(const void *outline);
// `gc_set_ground_outline_point` moves the point `point_index` of `outline` to the map offset
// (`x_offset`, `y_offset`) in meters from the position that `gc_draw_ground_ring` gets.
void gc_set_ground_outline_point(void *outline, int point_index, float x_offset, float y_offset);

#endif
