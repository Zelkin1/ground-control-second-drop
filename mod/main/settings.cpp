#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <windows.h>

#include "pathfinding.h"
#include "settings.h"

using namespace std;

namespace {

// Values of the `reverse_key` setting; `number` is the Windows virtual-key code of the key.
constexpr settings::SettingChoice_ reverseKeyChoices[] = {
    {
        .value = "alt",
        .englishLabel = "Alt",
        .frenchLabel = "Alt",
        .number = VK_MENU,
    },
    {
        .value = "ctrl",
        .englishLabel = "Ctrl",
        .frenchLabel = "Ctrl",
        .number = VK_CONTROL,
    },
    {
        .value = "shift",
        .englishLabel = "Shift",
        .frenchLabel = "Maj",
        .number = VK_SHIFT,
    },
};

}        // --------------------- END namespace ---------------------


// Rows in the order of the options tab; write_switches_doc.cpp copies their help into
// docs/SWITCHES.md.
const settings::Setting_ settings::rows[] = {
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "MOVEMENT",
        .frenchLabel = "D\xc9PLACEMENT",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "smoothroute",
        .switchSlot = &switches::IsSmoothRouteOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Route smoothing",
        .frenchLabel = "Lissage des routes",
        .docSection = "Movement",
        .help = "Squads drive smooth routes that keep clear of blocking terrain, with bends wide "
                "enough for their speed. The route of an order goes around parked squads, and the "
                "squad parks clear of them. In the coord mode, moving squads also re-route around "
                "squads that park on their way, but not around the parking positions of a squad "
                "that is behind them. That squad could not get past them and park there in time. "
                "Near the route end, a squad re-routes only when its own parking positions come "
                "close to the parked squad. When a vehicle squad re-routes while it moves, and a "
                "member behind the formation anchor has no clear way of its width to the anchor, "
                "the route planned before the re-route is still used, from the rearmost squad "
                "member up to the anchor. The members behind the anchor follow that route. A unit "
                "that is stuck behind blocking terrain drives around it.",
        .codeFiles = "smoothing.cpp, stamping.cpp, reroute.cpp, detour.cpp, formation.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "smoothdriving",
        .switchSlot = &switches::IsSmoothDrivingOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Smooth driving",
        .frenchLabel = "Conduite fluide",
        .docSection = "Movement",
        .help = "Each unit drives on its own lane beside the route, steers smoothly, and turns "
                "onto its final position without passing it. Vehicle squads drive in a column "
                "where the passage is narrow, and infantry squads never form a column. A squad "
                "waits for units that fall behind, so that its formation does not break up, and "
                "its units swap slots when that shortens their ways. A squad that gets a new "
                "order while it moves turns into its new route without stopping first.",
        .codeFiles = "lanes.cpp, steering.cpp, formation.cpp, route.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "orca",
        .switchSlot = &switches::IsOrcaOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Unit avoidance (ORCA)",
        .frenchLabel = "\xc9vitement des unit\xe9s",
        .docSection = "Movement",
        .help = "Moving units steer around the units near them (ORCA, optimal reciprocal "
                "collision avoidance), and a stopped unit steps aside for the moving units of its "
                "squad. A unit does not steer around a neighbor that its way clearly passes, and "
                "the units of one infantry squad do not steer around each other.",
        .codeFiles = "avoidance.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "squadscoordination",
        .switchSlot = &switches::IsSquadCoordinationOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Squad coordination",
        .frenchLabel = "Coordination des escouades",
        .docSection = "Movement",
        .help = "It acts only in the coord mode. Moving squads predict the paths of the other "
                "moving squads. A squad re-routes around another squad, passes a slower squad on "
                "the side, or slows down early; otherwise, it would have to wait. When the front "
                "of a squad is still behind the rear of another squad on the same way, it "
                "follows that squad, also off its lane. These re-routes, passes, slow-downs and "
                "follows act only with `smoothroute` on. Only squads of one side coordinate "
                "with each other: the player with its allies, or the computer. An APC does not "
                "steer around the units of its team that drive to board it.",
        .codeFiles = "moving_ahead.cpp, trial_routes.cpp, coordination.cpp, sim.h, avoidance.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "setupthreads",
        .switchSlot = &switches::IsSetUpThreadsOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Set-up threads",
        .frenchLabel = "Calcul en parall\xe8le",
        .docSection = "Path search and set-up",
        .help = "The route smoothing of several squads runs at the same time on several "
                "processor cores.",
        .codeFiles = "formation.cpp, workers.cpp, bridge.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "squadboarding",
        .switchSlot = &switches::IsSquadBoardingOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Whole-squad boarding",
        .frenchLabel = "Embarquement par escouade",
        .docSection = "Infantry",
        .help = "When one member of a squad boards an APC, the other members that drive to it "
                "board at once.",
        .codeFiles = "squad_boarding.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "formationboarding",
        .switchSlot = &switches::IsFormationBoardingOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Formation boarding",
        .frenchLabel = "Embarquement en formation",
        .docSection = "Infantry",
        .help = "It acts only in the form and coord modes. A squad that gets an order to board "
                "an APC drives to it in formation, on a formation route that does not go around "
                "that APC. A member boards when it comes within 2 APC radii of the APC center. "
                "When the APC moves more than 2 APC radii away from the route end, the squad "
                "plans a new formation route to the current position of the APC, at most once "
                "per second, and keeps chasing it in formation. When the formation anchor "
                "reaches the APC, the members that are still outside chase the APC as in the "
                "original game.",
        .codeFiles = "bridge.cpp, stamping.cpp",
    },
    {
        .kind = settings::SettingValueKind::CHOICE,
        .name = "reverse_key",
        .fieldOffset = offsetof(settings::ModConfig_, reverseKeyCode),
        .defaultValue = "alt",
        .choices = reverseKeyChoices,
        .choiceCount = ssize(reverseKeyChoices),
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Backward move key",
        .frenchLabel = "Touche marche arri\xe8re",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "crush",
        .switchSlot = &switches::IsCrushOn,
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Run-over kills",

        // Accents are Windows-1252 bytes. A literal ends after an escape that a hex digit follows,
        // or the compiler would read that digit as part of the escape.
        .frenchLabel = "\xc9"
                       "crasement",
        .docSection = "Infantry",
        .help = "A fast vehicle kills the enemy infantry that it drives over. Tanks and "
                "hovercraft do not steer around enemy infantry, their routes do not go around "
                "parked enemy infantry, and they can park on top of it. Enemy infantry still "
                "steers around them, and does all of the avoidance itself.",
        .codeFiles = "crush.cpp, avoidance.cpp, stamping.cpp, sim.h",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "disablehitslow",
        .fieldOffset = offsetof(settings::ModConfig_, isHitSlowdownDisabled),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "No hit slowdown",
        .frenchLabel = "Pas de ralenti sous le feu",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::VIDEO,
        .name = "borderless",
        .fieldOffset = offsetof(settings::ModConfig_, isBorderlessOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Borderless full screen",
        .frenchLabel = "Plein \xe9"
                       "cran sans bordure",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "GRASS",
        .frenchLabel = "HERBE",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "grass",
        .fieldOffset = offsetof(settings::ModConfig_, isGrassOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Grass",
        .frenchLabel = "Herbe",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_density",
        .fieldOffset = offsetof(settings::ModConfig_, grassDensityPercent),
        .defaultValue = "100",
        .minValue = settings::grassDensityMinPercent,
        .maxValue = settings::grassDensityMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Density",
        .frenchLabel = "Densit\xe9",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_sparsity",
        .fieldOffset = offsetof(settings::ModConfig_, grassSparsityPercent),
        .defaultValue = "20",
        .minValue = settings::grassSparsityMinPercent,
        .maxValue = settings::grassSparsityMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Bare patches",
        .frenchLabel = "Zones sans herbe",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_distance",
        .fieldOffset = offsetof(settings::ModConfig_, grassDistanceM),
        .defaultValue = "1100",
        .minValue = settings::grassDistanceMinM,
        .maxValue = settings::grassDistanceMaxM,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Distance",
        .frenchLabel = "Distance",
        .unitText = " m",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_size",
        .fieldOffset = offsetof(settings::ModConfig_, grassSizePercent),
        .defaultValue = "80",
        .minValue = settings::grassSizeMinPercent,
        .maxValue = settings::grassSizeMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Size",
        .frenchLabel = "Taille",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_brightness",
        .fieldOffset = offsetof(settings::ModConfig_, grassBrightnessPercent),
        .defaultValue = "100",
        .minValue = settings::grassBrightnessMinPercent,
        .maxValue = settings::grassBrightnessMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Brightness",
        .frenchLabel = "Luminosit\xe9",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_wind",
        .fieldOffset = offsetof(settings::ModConfig_, grassWindPercent),
        .defaultValue = "200",
        .minValue = settings::grassWindMinPercent,
        .maxValue = settings::grassWindMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Wind",
        .frenchLabel = "Vent",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_gust_sheen",
        .fieldOffset = offsetof(settings::ModConfig_, grassGustSheenPercent),
        .defaultValue = "70",
        .minValue = settings::grassGustSheenMinPercent,
        .maxValue = settings::grassGustSheenMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Gust sheen",
        .frenchLabel = "Reflet des rafales",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_gust_sheen_fog",
        .fieldOffset = offsetof(settings::ModConfig_, grassGustSheenFogPercent),
        .defaultValue = "70",
        .minValue = settings::grassGustSheenMinPercent,
        .maxValue = settings::grassGustSheenMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Gust sheen in fog",
        .frenchLabel = "Reflet des rafales (brouillard)",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "grass_trample",
        .fieldOffset = offsetof(settings::ModConfig_, isGrassTrampleOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Trampled grass",
        .frenchLabel = "Herbe pi\xe9tin\xe9"
                       "e",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "grass_soft_edges",
        .fieldOffset = offsetof(settings::ModConfig_, isGrassSoftEdgesOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Soft edges",
        .frenchLabel = "Bords adoucis",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "grass_edge_softness",
        .fieldOffset = offsetof(settings::ModConfig_, grassEdgeSoftnessPercent),
        .defaultValue = "80",
        .minValue = settings::grassEdgeSoftnessMinPercent,
        .maxValue = settings::grassEdgeSoftnessMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Edge softness",
        .frenchLabel = "Douceur des bords",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "grass_trilinear",
        .fieldOffset = offsetof(settings::ModConfig_, isGrassTrilinearOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Trilinear filtering",
        .frenchLabel = "Filtrage trilin\xe9"
                       "aire",
    },
    {
        .kind = settings::SettingValueKind::FLOAT,
        .name = "grass_mip_bias",
        .fieldOffset = offsetof(settings::ModConfig_, grassMipBias),
        .defaultValue = "0.0",
        .minValue = settings::grassMipBiasMin,
        .maxValue = settings::grassMipBiasMax,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Mipmap bias",
        .frenchLabel = "D\xe9"
                       "calage des mipmaps",
        .unitText = "",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "grass_hide_game_weeds",
        .fieldOffset = offsetof(settings::ModConfig_, areGameWeedsHidden),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Hide game weeds",
        .frenchLabel = "Masquer les herbes du jeu",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "MAP",
        .frenchLabel = "CARTE",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "fog_of_war",
        .fieldOffset = offsetof(settings::ModConfig_, isFogOfWarOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Fog of war",
        .frenchLabel = "Brouillard de guerre",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "fog_of_war_gray",
        .fieldOffset = offsetof(settings::ModConfig_, isExploredGroundGray),
        .defaultValue = "false",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Gray fog of war",
        .frenchLabel = "Brouillard gris",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "fog_of_war_gray_only",
        .fieldOffset = offsetof(settings::ModConfig_, isUnexploredGroundGray),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "No black fog, gray only",
        .frenchLabel = "Sans noir, gris seulement",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "terrain_renderer",
        .fieldOffset = offsetof(settings::ModConfig_, isTerrainRendererOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Fast terrain draw",
        .frenchLabel = "Dessin rapide du terrain",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "CAMERA",
        .frenchLabel = "CAM\xc9RA",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "camera_zoom_range",
        .fieldOffset = offsetof(settings::ModConfig_, isCameraZoomRangeOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Zoom from 15 to 130 m",
        .frenchLabel = "Zoom de 15 \xe0 130 m",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "SOUND",
        .frenchLabel = "SON",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "music_loop",
        .fieldOffset = offsetof(settings::ModConfig_, isMusicLoopOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Music on repeat",
        .frenchLabel = "Musique en boucle",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "music_loop_pause",
        .fieldOffset = offsetof(settings::ModConfig_, musicLoopPauseSec),
        .defaultValue = "0",
        .minValue = 0,
        .maxValue = settings::musicLoopPauseMaxSec,
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Pause between plays",
        .frenchLabel = "Pause entre deux lectures",
        .unitText = " s",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "DROPSHIPS",
        .frenchLabel = "VAISSEAUX",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "dropship_reinforce",
        .fieldOffset = offsetof(settings::ModConfig_, areCalledDropshipsOn),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Call, reinforcement, healing",
        .frenchLabel = "Appel, renforts et soins",
        .docSection = "Called dropships",
        .help = "Once the dropships of the mission have dropped their units, the player can "
                "call an empty dropship to land where they choose. A standing called dropship "
                "brings back the lost members of nearby player squads, and heals the nearby "
                "units of its team and its allies. The Command APCs no longer heal.",
        .codeFiles =
            "dropship_call.cpp, dropship_server.cpp, dropship_reinforce.cpp, dropship_heal.cpp",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "dropship_call_explored",
        .fieldOffset = offsetof(settings::ModConfig_, isDropshipCallExploredOnly),
        .defaultValue = "true",
        .applyTime = settings::ApplyTime::MISSION_START,
        .englishLabel = "Call on explored ground only",
        .frenchLabel = "Appel en terrain explor\xe9 seulement",
    },
    {
        .kind = settings::SettingValueKind::WHOLE,
        .name = "dropship_downwash",
        .fieldOffset = offsetof(settings::ModConfig_, dropshipDownwashPercent),
        .defaultValue = "100",
        .minValue = settings::dropshipDownwashMinPercent,
        .maxValue = settings::dropshipDownwashMaxPercent,
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Dropship downwash",
        .frenchLabel = "Souffle des vaisseaux",
        .unitText = " %",
    },
    {
        .kind = settings::SettingValueKind::HEADING,
        .englishLabel = "MOD",
        .frenchLabel = "MOD",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = "profiler",
        .fieldOffset = offsetof(settings::ModConfig_, isProfilerOn),
        .defaultValue = "false",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Frame time log",
        .frenchLabel = "Journal des temps d'image",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = api::buildCheckSettingName,
        .fieldOffset = offsetof(settings::ModConfig_, isBuildCheckOn),
        .defaultValue = "false",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Mod off for other game versions (restart)",
        .frenchLabel = "Mod inactif pour les autres versions (red\xe9marrage)",
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .name = api::debugModeSettingName,
        .fieldOffset = offsetof(settings::ModConfig_, isDebugModeOn),
        .defaultValue = "false",
        .applyTime = settings::ApplyTime::ACCEPT,
        .englishLabel = "Debug checks in the log (slower)",
        .frenchLabel = "Contr\xf4les de d\xe9"
                       "bogage dans le journal (plus lent)",
    },
    // Rows without a control, set only by gcsd_settings.ini lines; for a switch row without a
    // default, the value from switches.cpp is used. Other menus write the final four rows
    // (mod/main/README.md).
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::OFF,
        .name = "fullsearch",
        .switchSlot = &switches::IsFullSearchOn,
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::OFF,
        .name = "parkedpush",
        .switchSlot = &switches::IsParkedPushOn,
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::OFF,
        .name = "squadfriends",
        .switchSlot = &switches::IsSquadFriendOn,
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::OFF,
        .name = "gamelayout",
        .switchSlot = &switches::IsGameLayoutOn,
    },
    {
        .kind = settings::SettingValueKind::ON_OFF,
        .page = settings::OptionsPage::OFF,
        .name = "boardingactivetest",
        .switchSlot = &switches::IsBoardingActiveTestOn,
        .docSection = "Infantry",
        .help = "Squad boarding skips the units that the game marks inactive. When off, it tests "
                "only that a unit is alive and rides in no carrier, as in earlier releases.",
        .codeFiles = "squad_boarding.cpp",
    },
    {
        .kind = settings::SettingValueKind::RESOLUTION,
        .page = settings::OptionsPage::OFF,
        .name = "resolution",
        .defaultValue = "off",
    },
    {
        .kind = settings::SettingValueKind::SCALE,
        .page = settings::OptionsPage::OFF,
        .name = "ui_scale",
        .fieldOffset = offsetof(settings::ModConfig_, interfaceScaleFactor),
        .defaultValue = "1.5",
    },
    {
        .kind = settings::SettingValueKind::SCALE,
        .page = settings::OptionsPage::OFF,
        .name = "menu_scale",
        .fieldOffset = offsetof(settings::ModConfig_, menuScaleFactor),
        .defaultValue = "1.94",        // TODO: confirm the reason for this value
    },
    {
        .kind = settings::SettingValueKind::FLOAT,
        .page = settings::OptionsPage::OFF,
        .name = "ai_voice_volume",
        .fieldOffset = offsetof(settings::ModConfig_, aiVoiceVolume),
        .defaultValue = "0.6",
        .minValue = 0.0f,
        .maxValue = 1.0f,
    },
};

const int settings::rowCount = ssize(settings::rows);
static_assert(ssize(settings::rows) <= settings::maxRows, "maxRows is too small");


// `settings::findIndex` compares `name` with the name of each table row in turn. Heading
// rows have no name and never match.
int settings::findIndex(const char *name) {
    for (int i = 0; i < settings::rowCount; i++) {
        const char *rowName = settings::rows[i].name;
        if (rowName && (strcmp(rowName, name) == 0))
            return i;
    }
    return -1;
}


// `settings::findDefaultNumber` gives option sliders their reset value. It parses the
// default text of the setting `name` with `strtof`.
float settings::findDefaultNumber(const char *name) {
    int index = settings::findIndex(name);
    if (index < 0)
        return 0;
    float defaultNumber = strtof(settings::rows[index].defaultValue, nullptr);
    return defaultNumber;
}
