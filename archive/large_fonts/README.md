# Large fonts (archived)

This folder keeps a finished experiment that is not part of the mod. The mod build does not compile these files, and the release does not ship them.

The experiment made the game text sharp when the interface is scaled. A tool draws each game font again at 4 times its size in Orbitron Black, and a core module makes the game sample the glyphs from the large images. The glyph boxes, the colors and the shadow of each game font stay the same, so the text layout does not change. The game details are in [docs/game/drawing.md](../../docs/game/drawing.md), section "Fonts".

## Files

- `make_hd_fonts.py` reads the 13 game fonts from the game archives and writes, for each font file `<name>.tga`, a large image `gcmod_hd_<name>.tga` in the same folder below `build/large_fonts/data`. For `font_mui`, `font_mui_ond` and `font_mui_px`, it also writes a font of small digits, `gcmod_digits_<name>.tga` with its `.txt` table and its large image. The option sliders used these digits for their numbers.
- `hd_fonts.c` is the core module. Its hook of the font load (`VSpace2D::LoadV2D_Font`, 0x431ac0) loads the large image and the digit font next to each game font. Its hook of the 2D image draw (renderer slot 40, 0x434ab0) draws glyphs from the large image while the interface is scaled and the textures are not in original mode (F11).
- `fonts/Orbitron.ttf` is the Orbitron variable font, under the SIL Open Font License in `fonts/OFL.txt`.

## Use it again

1. Run `C:/Users/alexi/anaconda3/python.exe -I archive/large_fonts/make_hd_fonts.py`. To read the archives of another game folder, give that folder as the first argument.
2. Copy `hd_fonts.c` to `mod/interface/`, and add it to `CORE_SOURCES` in `mod/build.sh`.
3. Declare `install_hd_font_hooks` and `find_digit_font` in `mod/core/mod.h`, and call `install_hd_font_hooks(host->install_hook)` in `start_core` (`mod/core/core.c`), after `install_title_screen_hooks`.
4. Add the two functions that `hd_fonts.c` calls, and declare them in `mod/core/mod.h`:
   - `bool is_interface_scaled(void)` in `mod/interface/ui_scale.c` returns `is_scaled`.
   - `bool is_original_texture_mode(void)` in `mod/interface/texture_switch.c` returns `is_original_mode`.
5. For the small slider digits, make `draw_slider_number` in `mod/interface/options_page.c` use `find_digit_font(font)` when it returns a font. Copy the letter spacing byte at font `+0x120c` from the slider font first: the menu font cache sets it to 0 after the load.
6. Copy the contents of `build/large_fonts/data` into the `data` folder of the game. The game loads its fonts once at start, so restart the game.
