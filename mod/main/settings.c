#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "pathfinding.h"
#include "settings.h"

// Values of the `reverse_key` setting. `number` is the Windows virtual-key code that
// reverse_order.c passes to `GetAsyncKeyState`.
static const SettingChoice REVERSE_KEY_CHOICES[] = {
    {
        .value = "alt",
        .english_label = "Alt",
        .french_label = "Alt",
        .number = VK_MENU,
    },
    {
        .value = "ctrl",
        .english_label = "Ctrl",
        .french_label = "Ctrl",
        .number = VK_CONTROL,
    },
    {
        .value = "shift",
        .english_label = "Shift",
        .french_label = "Maj",
        .number = VK_SHIFT,
    },
};

// mod_options.c builds the "second drop" options tab from this table, with the controls in row
// order. The `help`, `doc_section`, and `code_files` texts are user-facing:
// tools/mod/write_switches_doc.c copies them into docs/SWITCHES.md.
//
// French labels write accented letters as Windows-1252 bytes, such as `\xe9` for e acute. A
// literal is split after an escape when a letter from a to f follows it; otherwise, the compiler
// would read that letter as one more hex digit of the escape.
const Setting SETTINGS[] = {
    {
        .kind = SETTING_HEADING,
        .english_label = "MOVEMENT",
        .french_label = "D\xc9PLACEMENT",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "smoothroute",
        .switch_flag = &switches_is_smooth_route_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Route smoothing",
        .french_label = "Lissage des routes",
        .doc_section = "Movement",
        .help = "Squads drive smooth routes that keep clear of blocking terrain, with bends wide "
                "enough for their speed. The route of an order goes around parked squads, and the "
                "squad parks clear of them. In the coord mode, moving squads also re-route around "
                "squads that park on their way, but not around the parking positions of a squad "
                "that is behind them. That squad could not get past them and park there in time. "
                "Near the route end, a squad re-routes only when "
                "its own parking positions come close to the parked squad. When a vehicle squad "
                "re-routes while it moves, and a member behind the formation anchor has no clear "
                "way of its width to the anchor, the squad keeps its old route from its rearmost "
                "member up to the anchor. The members behind the anchor then follow that old "
                "route. A unit that is stuck behind blocking terrain drives around it.",
        .code_files = "smoothing.c, stamping.c, reroute.c, detour.c, formation.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "smoothdriving",
        .switch_flag = &switches_is_smooth_driving_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Smooth driving",
        .french_label = "Conduite fluide",
        .doc_section = "Movement",
        .help = "Each unit drives on its own lane beside the route, steers smoothly, and turns "
                "onto its final position without passing it. Vehicle squads drive in a column "
                "where the passage is narrow, and infantry squads keep their square formation. "
                "The squad keeps its shape: it waits for units that fall behind, and its units "
                "swap slots when that shortens their ways. A squad that gets a new order while it "
                "moves turns into its new route without stopping first.",
        .code_files = "lanes.c, steering.c, formation.c, route.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "orca",
        .switch_flag = &switches_is_orca_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Unit avoidance (ORCA)",
        .french_label = "\xc9vitement des unit\xe9s",
        .doc_section = "Movement",
        .help = "Moving units steer around the units near them (ORCA, optimal reciprocal "
                "collision avoidance), and a stopped unit steps aside for the moving units of its "
                "squad. A unit does not steer around a neighbor that its way clearly passes, and "
                "the units of one infantry squad do not steer around each other.",
        .code_files = "avoidance.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "squadscoordination",
        .switch_flag = &switches_is_squad_coordination_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Squad coordination",
        .french_label = "Coordination des escouades",
        .doc_section = "Movement",
        .help = "It acts only in the coord mode. Moving squads predict the paths of the other "
                "moving squads. A squad re-routes around another squad, passes a slower squad on "
                "the side, or slows down early; otherwise, it would have to wait. When the front "
                "of a squad is still behind the rear of another squad on the same way, it "
                "follows that squad, also off its lane. These re-routes, passes, slow-downs and "
                "follows act only with `--smoothroute` on. Only squads of one side coordinate "
                "with each other: the player with its allies, or the computer. An APC does not "
                "steer around the units of its team that drive to board it.",
        .code_files = "moving_ahead.c, coordination.c, sim.h, avoidance.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "setupthreads",
        .switch_flag = &switches_is_set_up_threads_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Set-up threads",
        .french_label = "Calcul en parall\xe8le",
        .doc_section = "Path search and set-up",
        .help = "The route smoothing of several squads runs at the same time on several "
                "processor cores.",
        .code_files = "formation.c, workers.c, bridge.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "squadboarding",
        .switch_flag = &switches_is_squad_boarding_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Whole-squad boarding",
        .french_label = "Embarquement par escouade",
        .doc_section = "Infantry",
        .help = "When one member of a squad boards an APC, the other members that drive to it "
                "board at once.",
        .code_files = "squad_boarding.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "formationboarding",
        .switch_flag = &switches_is_formation_boarding_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Formation boarding",
        .french_label = "Embarquement en formation",
        .doc_section = "Infantry",
        .help = "It acts only in the form and coord modes. A squad that gets an order to board "
                "an APC drives to it in formation, on a formation route that does not go around "
                "that APC. A member boards when it comes within 2 APC radii of the APC center. "
                "When the APC moves more than 2 APC radii away from the route end, the squad "
                "plans a new formation route to where the APC is now, at most once per second, "
                "and keeps chasing it in formation. When the formation anchor reaches the APC, "
                "the members that are still outside chase the APC as in the original game.",
        .code_files = "bridge.c, stamping.c, boarding.c",
    },
    {
        .kind = SETTING_CHOICE,
        .name = "reverse_key",
        .field_offset = offsetof(ModConfig, reverse_key),
        .default_value = "alt",
        .choices = REVERSE_KEY_CHOICES,
        .choice_count = sizeof REVERSE_KEY_CHOICES / sizeof REVERSE_KEY_CHOICES[0],
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Backward move key",
        .french_label = "Touche marche arri\xe8re",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "crush",
        .switch_flag = &switches_is_crush_on,
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Run-over kills",
        .french_label = "\xc9"
                        "crasement",
        .doc_section = "Infantry",
        .help = "A fast vehicle kills the enemy infantry that it drives over. Tanks and "
                "hovercraft do not steer around enemy infantry, their routes do "
                "not go around parked enemy infantry, and they can park on top of it. Enemy "
                "infantry still steers around them, and does all of the avoidance itself.",
        .code_files = "crush.c, avoidance.c, stamping.c, sim.h",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "disablehitslow",
        .field_offset = offsetof(ModConfig, is_hit_slowdown_disabled),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "No hit slowdown",
        .french_label = "Pas de ralenti sous le feu",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "neuralpathing",
        .switch_flag = &switches_is_neural_pathing_on,
        .default_value = "false",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Neural pathing",
        .french_label = "Pilotage neuronal",
    },
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_ON_VIDEO_PAGE,
        .name = "borderless",
        .field_offset = offsetof(ModConfig, is_borderless_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Borderless full screen",
        .french_label = "Plein \xe9"
                        "cran sans bordure",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "GRASS",
        .french_label = "HERBE",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "grass",
        .field_offset = offsetof(ModConfig, is_grass_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Grass",
        .french_label = "Herbe",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_density",
        .field_offset = offsetof(ModConfig, grass_density_percent),
        .default_value = "100",
        .min_value = GRASS_DENSITY_MIN_PERCENT,
        .max_value = GRASS_DENSITY_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Density",
        .french_label = "Densit\xe9",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_sparsity",
        .field_offset = offsetof(ModConfig, grass_sparsity_percent),
        .default_value = "20",
        .min_value = GRASS_SPARSITY_MIN_PERCENT,
        .max_value = GRASS_SPARSITY_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Bare patches",
        .french_label = "Zones sans herbe",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_distance",
        .field_offset = offsetof(ModConfig, grass_distance_meters),
        .default_value = "1100",
        .min_value = GRASS_DISTANCE_MIN_METERS,
        .max_value = GRASS_DISTANCE_MAX_METERS,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Distance",
        .french_label = "Distance",
        .unit = " m",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_size",
        .field_offset = offsetof(ModConfig, grass_size_percent),
        .default_value = "80",
        .min_value = GRASS_SIZE_MIN_PERCENT,
        .max_value = GRASS_SIZE_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Size",
        .french_label = "Taille",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_brightness",
        .field_offset = offsetof(ModConfig, grass_brightness_percent),
        .default_value = "100",
        .min_value = GRASS_BRIGHTNESS_MIN_PERCENT,
        .max_value = GRASS_BRIGHTNESS_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Brightness",
        .french_label = "Luminosit\xe9",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_wind",
        .field_offset = offsetof(ModConfig, grass_wind_percent),
        .default_value = "200",
        .min_value = GRASS_WIND_MIN_PERCENT,
        .max_value = GRASS_WIND_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Wind",
        .french_label = "Vent",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_gust_sheen",
        .field_offset = offsetof(ModConfig, grass_gust_sheen_percent),
        .default_value = "70",
        .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
        .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Gust sheen",
        .french_label = "Reflet des rafales",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_gust_sheen_fog",
        .field_offset = offsetof(ModConfig, grass_gust_sheen_fog_percent),
        .default_value = "70",
        .min_value = GRASS_GUST_SHEEN_MIN_PERCENT,
        .max_value = GRASS_GUST_SHEEN_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Gust sheen in fog",
        .french_label = "Reflet des rafales (brouillard)",
        .unit = " %",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "grass_trample",
        .field_offset = offsetof(ModConfig, is_grass_trample_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Trampled grass",
        .french_label = "Herbe pi\xe9tin\xe9"
                        "e",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "grass_soft_edges",
        .field_offset = offsetof(ModConfig, is_grass_soft_edges_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Soft edges",
        .french_label = "Bords adoucis",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "grass_edge_softness",
        .field_offset = offsetof(ModConfig, grass_edge_softness_percent),
        .default_value = "80",
        .min_value = GRASS_EDGE_SOFTNESS_MIN_PERCENT,
        .max_value = GRASS_EDGE_SOFTNESS_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Edge softness",
        .french_label = "Douceur des bords",
        .unit = " %",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "grass_trilinear",
        .field_offset = offsetof(ModConfig, is_grass_trilinear_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Trilinear filtering",
        .french_label = "Filtrage trilin\xe9"
                        "aire",
    },
    {
        .kind = SETTING_FLOAT,
        .name = "grass_mip_bias",
        .field_offset = offsetof(ModConfig, grass_mip_bias),
        .default_value = "0.0",
        .min_value = GRASS_MIP_BIAS_MIN,
        .max_value = GRASS_MIP_BIAS_MAX,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Mipmap bias",
        .french_label = "D\xe9"
                        "calage des mipmaps",
        .unit = "",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "grass_hide_game_weeds",
        .field_offset = offsetof(ModConfig, is_game_weeds_hidden),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Hide game weeds",
        .french_label = "Masquer les herbes du jeu",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "TREES",
        .french_label = "ARBRES",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "detailed_trees",
        .field_offset = offsetof(ModConfig, is_detailed_trees_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Detailed trees",
        .french_label = "Arbres d\xe9taill\xe9s",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "tree_wind",
        .field_offset = offsetof(ModConfig, tree_wind_percent),
        .default_value = "70",
        .min_value = TREE_WIND_MIN_PERCENT,
        .max_value = TREE_WIND_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Wind",
        .french_label = "Vent",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "tree_leaf_grass_color",
        .field_offset = offsetof(ModConfig, tree_leaf_grass_color_percent),
        .default_value = "50",
        .min_value = TREE_LEAF_GRASS_COLOR_MIN_PERCENT,
        .max_value = TREE_LEAF_GRASS_COLOR_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Leaf color from the grass",
        .french_label = "Feuilles couleur de l'herbe",
        .unit = " %",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "remove_map_trees",
        .field_offset = offsetof(ModConfig, is_map_trees_removed),
        .default_value = "false",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Remove map trees",
        .french_label = "Retirer les arbres des cartes",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "procedural_trees",
        .field_offset = offsetof(ModConfig, is_procedural_trees_on),
        .default_value = "false",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Procedural trees",
        // The labels split the string after `\xe9`; otherwise, the compiler would read the next
        // `d` as part of the hex escape.
        .french_label = "Arbres proc\xe9"
                        "duraux",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_density",
        .field_offset = offsetof(ModConfig, procedural_tree_density_percent),
        .default_value = "100",
        .min_value = PROCEDURAL_TREE_DENSITY_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_DENSITY_MAX_PERCENT,
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Procedural tree density",
        .french_label = "Densit\xe9 des arbres proc\xe9"
                        "duraux",
        .unit = " %",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "procedural_tree_clumps",
        .field_offset = offsetof(ModConfig, is_procedural_tree_clumps_on),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Procedural trees in clumps",
        .french_label = "Arbres proc\xe9"
                        "duraux en bosquets",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_width",
        .field_offset = offsetof(ModConfig, procedural_tree_width_percent),
        .default_value = "200",
        .min_value = PROCEDURAL_TREE_SIZE_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_SIZE_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree width",
        .french_label = "Largeur des arbres proc\xe9"
                        "duraux",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_height",
        .field_offset = offsetof(ModConfig, procedural_tree_height_percent),
        .default_value = "300",
        .min_value = PROCEDURAL_TREE_SIZE_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_SIZE_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree height",
        .french_label = "Hauteur des arbres proc\xe9"
                        "duraux",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_size_variety",
        .field_offset = offsetof(ModConfig, procedural_tree_size_variety_percent),
        .default_value = "25",
        .min_value = PROCEDURAL_TREE_SIZE_VARIETY_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_SIZE_VARIETY_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree size variety",
        .french_label = "Vari\xe9t\xe9 de taille des arbres",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_grass_color",
        .field_offset = offsetof(ModConfig, procedural_tree_grass_color_percent),
        .default_value = "50",
        .min_value = PROCEDURAL_TREE_GRASS_COLOR_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_GRASS_COLOR_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree color from the grass",
        .french_label = "Arbres couleur de l'herbe",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_brightness",
        .field_offset = offsetof(ModConfig, procedural_tree_brightness_percent),
        .default_value = "100",
        .min_value = PROCEDURAL_TREE_BRIGHTNESS_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_BRIGHTNESS_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree brightness",
        .french_label = "Luminosit\xe9 des arbres proc\xe9"
                        "duraux",
        .unit = " %",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "procedural_tree_wind",
        .field_offset = offsetof(ModConfig, procedural_tree_wind_percent),
        .default_value = "100",
        .min_value = PROCEDURAL_TREE_WIND_MIN_PERCENT,
        .max_value = PROCEDURAL_TREE_WIND_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Procedural tree wind",
        .french_label = "Vent sur les arbres proc\xe9"
                        "duraux",
        .unit = " %",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "MAP",
        .french_label = "CARTE",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "fog_of_war",
        .field_offset = offsetof(ModConfig, is_fog_of_war_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Fog of war",
        .french_label = "Brouillard de guerre",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "fog_of_war_gray",
        .field_offset = offsetof(ModConfig, is_fog_of_war_gray_on),
        .default_value = "false",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Gray fog of war",
        .french_label = "Brouillard gris",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "fog_of_war_gray_only",
        .field_offset = offsetof(ModConfig, is_fog_of_war_gray_only_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "No black fog, gray only",
        .french_label = "Sans noir, gris seulement",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "fog_of_war_fade",
        .field_offset = offsetof(ModConfig, is_fog_of_war_fade_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Fog fade-in",
        .french_label = "Fondu du brouillard",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "terrain_renderer",
        .field_offset = offsetof(ModConfig, is_terrain_renderer_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Fast terrain draw",
        .french_label = "Dessin rapide du terrain",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "CAMERA",
        .french_label = "CAM\xc9RA",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "camera_zoom_range",
        .field_offset = offsetof(ModConfig, is_camera_zoom_range_on),
        .default_value = "true",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Zoom from 15 to 130 m",
        .french_label = "Zoom de 15 \xe0 130 m",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "SOUND",
        .french_label = "SON",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "music_loop",
        .field_offset = offsetof(ModConfig, is_music_loop_on),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Music on repeat",
        .french_label = "Musique en boucle",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "music_loop_pause",
        .field_offset = offsetof(ModConfig, music_loop_pause_seconds),
        .default_value = "0",
        .min_value = 0,
        .max_value = MUSIC_LOOP_PAUSE_MAX_SECONDS,
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Pause between plays",
        .french_label = "Pause entre deux lectures",
        .unit = " s",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "DROPSHIPS",
        .french_label = "VAISSEAUX",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "dropship_reinforce",
        .field_offset = offsetof(ModConfig, is_dropship_reinforce_on),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Call, reinforcement, healing",
        .french_label = "Appel, renforts et soins",
        .doc_section = "Called dropships",
        .help = "Once the dropships of the mission have dropped their units, the player can "
                "call an empty dropship to land where they choose. A "
                "standing called dropship brings back the lost members of nearby player squads, "
                "and heals the nearby units of its team and its allies. The Command APCs no "
                "longer heal.",
        .code_files = "dropship_call.c, dropship_server.c, dropship_reinforce.c, dropship_heal.c",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "dropship_call_explored",
        .field_offset = offsetof(ModConfig, is_dropship_call_explored_on),
        .default_value = "true",
        .apply_time = APPLY_AT_MISSION_START,
        .english_label = "Call on explored ground only",
        .french_label = "Appel en terrain explor\xe9 seulement",
    },
    {
        .kind = SETTING_WHOLE,
        .name = "dropship_downwash",
        .field_offset = offsetof(ModConfig, dropship_downwash_percent),
        .default_value = "100",
        .min_value = DROPSHIP_DOWNWASH_MIN_PERCENT,
        .max_value = DROPSHIP_DOWNWASH_MAX_PERCENT,
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Dropship downwash",
        .french_label = "Souffle des vaisseaux",
        .unit = " %",
    },
    {
        .kind = SETTING_HEADING,
        .english_label = "MOD",
        .french_label = "MOD",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "profiler",
        .field_offset = offsetof(ModConfig, is_profiler_on),
        .default_value = "false",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Frame time log",
        .french_label = "Journal des temps d'image",
    },
    {
        .kind = SETTING_ON_OFF,
        .name = "exe_check",
        .field_offset = offsetof(ModConfig, is_exe_check_on),
        .default_value = "false",
        .apply_time = APPLY_AT_ACCEPT,
        .english_label = "Mod off for other game versions (restart)",
        .french_label = "Mod inactif pour les autres versions (red\xe9marrage)",
    },
    // mod_options.c builds no control for the rows below, and only a line of gcsd_settings.ini
    // sets them. The switch rows have no default, and each switch keeps its value from switches.c
    // until a line sets it. The video menu (resolution.c), the scale sliders (ui_scale.c), and the
    // AI voice slider (ai_voice_volume.c) write the lines of the last four rows.
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_OFF_PAGE,
        .name = "fullsearch",
        .switch_flag = &switches_is_full_search_on,
    },
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_OFF_PAGE,
        .name = "parkedpush",
        .switch_flag = &switches_is_parked_push_on,
    },
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_OFF_PAGE,
        .name = "squadfriends",
        .switch_flag = &switches_is_squad_friend_on,
    },
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_OFF_PAGE,
        .name = "gamelayout",
        .switch_flag = &switches_is_game_layout_on,
    },
    {
        .kind = SETTING_ON_OFF,
        .page = SETTING_OFF_PAGE,
        .name = "neuralparallel",
        .switch_flag = &switches_is_neural_parallel_on,
    },
    {
        .kind = SETTING_RESOLUTION,
        .page = SETTING_OFF_PAGE,
        .name = "resolution",
        .default_value = "off",
    },
    {
        .kind = SETTING_SCALE,
        .page = SETTING_OFF_PAGE,
        .name = "ui_scale",
        .field_offset = offsetof(ModConfig, ui_scale_factor),
        .default_value = "1.5",
    },
    {
        .kind = SETTING_SCALE,
        .page = SETTING_OFF_PAGE,
        .name = "menu_scale",
        .field_offset = offsetof(ModConfig, menu_scale_factor),
        .default_value = "1.94",        // TODO: confirm the reason for this value
    },
    {
        .kind = SETTING_FLOAT,
        .page = SETTING_OFF_PAGE,
        .name = "ai_voice_volume",
        .field_offset = offsetof(ModConfig, ai_voice_volume),
        .default_value = "0.6",
        .min_value = 0,
        .max_value = 1,
    },
};

const int SETTING_COUNT = sizeof SETTINGS / sizeof SETTINGS[0];
_Static_assert(sizeof SETTINGS / sizeof SETTINGS[0] <= MAX_SETTINGS, "MAX_SETTINGS is too small");


// `settings_find_setting_index` compares `name` with the name of each table row in turn. Heading
// rows have no name and never match.
int settings_find_setting_index(const char *name) {
    for (int setting_index = 0; setting_index < SETTING_COUNT; setting_index++) {
        const char *setting_name = SETTINGS[setting_index].name;
        if (setting_name && !strcmp(setting_name, name))
            return setting_index;
    }
    return -1;
}


// `settings_find_setting_default_number` gives option sliders their reset value. It parses the
// default text of the setting `name` with `strtof`.
float settings_find_setting_default_number(const char *name) {
    int setting_index = settings_find_setting_index(name);
    if (setting_index < 0)
        return 0;
    return strtof(SETTINGS[setting_index].default_value, NULL);
}
