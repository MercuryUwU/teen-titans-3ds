// Teen Titans: the Map page. See games/titans/map.h.
#define BASE   0x19980C         // the data block in the ROM
#define NWORLD 8                // levels in its list
#define WORLD0 0
#define PLAYER 0x2001FAC        // pointer to the Titan being played
#define LAYERS 0x2003700        // first picture layer
#define NEW_GAME(n) (!strncmp(n, "Tutorial", 8))        // the room where a new game starts
#include <string.h>
// the names that the game's own room files have, written out
static void place_name(const char *n, const char **a, const char **b) {
    static const char *const part[][2] = {
        { "Bridge", "Bridge" }, { "Park", "Park" }, { "DT", "Downtown" }, { "MT", "Midtown" }, { "Jinx", "" }, { "Basement_Gara", "Garage" }, { "Basement", "Basement" },
        { "Lobby", "Lobby" }, { "Quarters", "Quarters" }, { "Staircase", "Stairs" }, { "Roof", "Roof" }, { "Shore", "Shore" }, { "Danger", "Danger room" },
        { "ComputerRoom", "Computer room" }, { "Lounge", "Lounge" }, { "Water", "Shore" }, { "Tutorial", "Training" }, { "Clone", "Clone facilities" },
        { "Laboratories", "Laboratories" }, { "Entrance", "Entrance" }, { "Sanctuary", "Sanctuary" }, { "Escape", "Escape shaft" }, { "Shaft", "Shaft" }, { "Exit", "Exit" },
        { "Street", "Streets" } };
    *a = !strncmp(n, "Hive", 4) ? "Hive" : !strncmp(n, "SW", 2) || !strncmp(n, "Boss_G", 6) ? "Sewers" : !strncmp(n, "CT", 2) ? "City" : "Titans Tower";
    for (unsigned i = 0; i < sizeof part / sizeof *part; i++) if (strstr(n, part[i][0])) { *b = part[i][1]; return; }
}
#include "../titans/map.h"
const u8 panel_hue[3] = { 122, 70, 190 };       // Raven's purple
