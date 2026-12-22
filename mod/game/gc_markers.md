# gc_markers.h

This header exposes the functions of gc_markers.cpp to the rest of the mod: dotted rings and outlines on the ground, drawn with the game's order marker, and the loader of their textures.

- `gc::loadGameTexture` returns the game texture of the file `fileName`, or `nullptr`. A renderer reset, such as a mission load, frees all textures, also those that callers store.

- `gc::buildGroundRing` creates a dotted ring marker of `radiusM` on the game heap. The ring is never freed; callers store it and draw it again in later frames.

- `gc::drawGroundRing` draws `ring` with `texture` around the map point (`x`, `y`), at most once per frame: the game queues pointers to the ring lines, which a second draw would change.

- `gc::buildGroundOutline` creates a never-freed closed dotted outline that never turns, with as many points as a ring of `radiusM`: they lie on a 1 m circle until the caller moves them.

- `gc::getGroundOutlinePoints` returns the points of `outline`, which the caller may move: map offsets in meters from the position passed to `gc::drawGroundRing`.
