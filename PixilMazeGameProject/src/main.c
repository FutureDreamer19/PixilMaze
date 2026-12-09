// main.c
// Pixil Maze: Dungeons Escape for the STM32L476RG
// Runs the 4 level story, Skull Dungeon route, and 5 endings using a flat state machine in C and ARM assembly

#include <stdint.h>
#include "../inc/uart_io.h"
#include "../inc/art.h"

// Assembly functions defined in game_asm.s for health, honor, combat, and puzzle checks
extern int32_t asm_health_manager(int32_t current_hp, int32_t delta);
extern int32_t asm_honor_manager(int32_t current_honor, int32_t delta);
extern int32_t asm_calc_damage(int32_t base_dmg, int32_t is_hard, int32_t is_fighter);
extern int32_t asm_verify_code(int32_t entered_val, int32_t expected_val);

// Game states that match the state machine diagram
typedef enum {
    STATE_MAIN_MENU = 0,        /* State 0: main menu */
    STATE_CHAR_SELECT = 1,      /* State 1: character creation and difficulty */
    STATE_EXPLORE = 2,          /* State 2: main room hub */
    STATE_MAP_INV = 3,          /* State 3: map and inventory screen */
    STATE_DIALOGUE = 4,         /* State 4: talking to characters */
    STATE_PUZZLE = 5,           /* State 5: puzzle challenges */
    STATE_COMBAT_STEALTH = 6,   /* State 6: combat and stealth encounters */
    STATE_DUNGEON = 7,          /* State 7: Skull Dungeon capture route */
    STATE_FINAL_BOSS = 8,       /* State 8: final boss and honor check */
    STATE_WIN = 9,              /* State 9: win screen */
    STATE_GAME_OVER = 10,       /* State 10: game over screen */
    STATE_QUIT = 99             /* exits the main loop */
} GameState_t;

// Areas on the game map used to mark player position
typedef enum {
    LOC_HOSPITAL = 1,           /* Level 1 starting area */
    LOC_CITY     = 2,           /* Level 2 ruined city */
    LOC_FORTRESS = 3,           /* Level 3 Archduke Fortress */
    LOC_DUNGEON  = 4,           /* Capture sub route area */
    LOC_PALACE   = 5            /* Level 4 Skull King Palace */
} Location_t;

// Bit flags for player items so the whole inventory fits in 1 byte of SRAM
#define ITEM_KNIFE        (1U << 0) /* bit 0: Rusty Knife */
#define ITEM_CITY_MAP     (1U << 1) /* bit 1: City Map */
#define ITEM_POTION       (1U << 2) /* bit 2: Healing Potion */
#define ITEM_KEYCARD      (1U << 3) /* bit 3: Hospital Keycard */
#define ITEM_FORTRESS_KEY (1U << 4) /* bit 4: Fortress Key */
#define ITEM_BONE         (1U << 5) /* bit 5: Sharpened Bone */

// All player and game state data kept in one static struct so we never use malloc
typedef struct {
    char        name[24];        /* player chosen name */
    int32_t     is_fighter;      /* 1 = Fighter, 0 = Scout */
    int32_t     is_hard;         /* 0 = Easy, 1 = Hard */
    int32_t     health;          /* 0 to 100, updated by assembly Health Manager */
    int32_t     honor;           /* negative 10 to 10, updated by assembly Honor Manager */
    uint8_t     inventory;       /* bitmask for items currently held */
    uint8_t     saved_inventory; /* backup of items when sent to the dungeon */
    Location_t  location;        /* current area on the map */
    int32_t     story_step;      /* tracks where the player is inside a level */
    int32_t     branch_flag;     /* tracks which path the player picked in a level */
    int32_t     ending_id;       /* 1 through 5 for the different endings */
    const char *death_reason;    /* message shown if the player dies */
    GameState_t state;           /* active state in the state machine */
    GameState_t return_state;    /* state to go back to after closing the map */
} GameContext_t;

static GameContext_t g; /* single global game context stored in SRAM .bss */

// Calls the assembly Health Manager and switches to Game Over if health hits 0
static void apply_health(int32_t delta) {
    g.health = asm_health_manager(g.health, delta); /* update and clamp health in assembly */
    if (delta < 0) {
        io_puts("  [Health Manager] Health ");
        io_put_int(delta);
        io_puts(" | Current Health: ");
        io_put_int(g.health);
        io_puts("/100\n");
    } else if (delta > 0) {
        io_puts("  [Health Manager] Health +");
        io_put_int(delta);
        io_puts(" | Current Health: ");
        io_put_int(g.health);
        io_puts("/100\n");
    }

    // Trigger game over right away if health reached 0
    if (g.health <= 0) {
        g.state = STATE_GAME_OVER;
    }
}

// Calls the assembly Honor Manager and prints the updated honor status
static void apply_honor(int32_t delta) {
    g.honor = asm_honor_manager(g.honor, delta); /* update and clamp honor in assembly */
    if (delta != 0) {
        io_puts("  [Honor Manager]  Honor ");
        if (delta > 0) io_putc('+');
        io_put_int(delta);
        io_puts(" | Current Honor: ");
        io_put_int(g.honor);
        io_puts((g.honor >= 0) ? " (High Honor)\n" : " (Low Honor)\n");
    }
}

// Prints the top status bar with player info, health, honor, and map shortcut
static void print_hud(void) {
    io_puts("\n====================================================================\n");
    io_puts(" Player: ");
    io_puts(g.name);
    io_puts(" | Class: ");
    io_puts(g.is_fighter ? "Fighter" : "Scout");
    io_puts(" | Mode: ");
    io_puts(g.is_hard ? "Hard" : "Easy");
    io_puts("\n Health: [");
    io_put_int(g.health);
    io_puts("/100] | Honor: ");
    io_put_int(g.honor);
    io_puts((g.honor >= 0) ? " (High)" : " (Low)");
    io_puts(" | Commands: [M] Map & Inv\n");
    io_puts("====================================================================\n");
}

// Pauses until the user presses Enter, or returns M if they want to open the map
static char wait_for_enter(int allow_map) {
    char line[16];
    io_getline(line, sizeof(line));
    if (allow_map && (line[0] == 'm' || line[0] == 'M')) {
        return 'M'; /* player asked for the map */
    }
    return '\n';
}

// Keeps prompting until the user enters a choice like 1, 2, 3, or M for the map
static char get_menu_choice(int allow_map) {
    char line[16];
    while (1) {
        io_puts("> ");
        io_getline(line, sizeof(line));
        if (line[0] == '\0') continue; /* ignore blank lines */
        if (allow_map && (line[0] == 'm' || line[0] == 'M')) {
            return 'M'; /* signal caller to open map */
        }
        return line[0]; /* return the first typed character */
    }
}

// Reads puzzle answers and ignores spaces or commas, while still letting M open the map
static int read_puzzle_input(int32_t *out_val) {
    char buf[32];
    int i = 0;
    int32_t result = 0;
    int has_digit = 0;

    while (1) {
        io_getline(buf, sizeof(buf));
        if (buf[0] == '\0') continue; /* skip empty input */

        if (buf[0] == 'm' || buf[0] == 'M') {
            return 0; /* tell the puzzle state to open the map without penalty */
        }

        // Pull out only digits so formats like 23132 or 2,3,1,3,2 both work
        i = 0;
        result = 0;
        has_digit = 0;
        while (buf[i] != '\0') {
            if (buf[i] >= '0' && buf[i] <= '9') {
                result = result * 10 + (buf[i] - '0');
                has_digit = 1;
            }
            i++;
        }

        if (has_digit) {
            *out_val = result; /* store parsed answer */
            return 1;
        }
        io_puts(" Please enter numbers (or M for Map): ");
    }
}

// State 0: Main Menu
static void handle_main_menu(void) {
    io_clear_screen();
    io_puts(ART_TITLE); /* show ASCII title banner from Flash */
    io_puts("\n You wake up from a 9 month coma to find your family was kidnapped\n");
    io_puts(" by the Skull King. Your choices shape your Honor and your ending.\n\n");
    io_puts("  [1] Start Game\n");
    io_puts("  [2] How to Play / Controls\n");
    io_puts("  [3] Quit\n");

    char c = get_menu_choice(0);
    if (c == '1') {
        g.state = STATE_CHAR_SELECT; /* move to character setup */
    } else if (c == '2') {
        // Show basic controls and wait before returning to the menu
        io_puts("\n=== CONTROLS & RULES ===\n");
        io_puts(" * Type the number of your choice (1, 2, or 3) and press Enter.\n");
        io_puts(" * Type M at any room or puzzle prompt to open the Map and Inventory.\n");
        io_puts(" * Your decisions silently affect your Health, Honor, and final ending.\n");
        io_puts(" * Losing a fight in Level 2 or 3 can land you in the Skull Dungeon.\n");
        io_puts(" Press Enter to return to the Main Menu...");
        wait_for_enter(0);
    } else if (c == '3') {
        g.state = STATE_QUIT; /* stop the game loop */
    }
}

// State 1: Character Selection and Difficulty Setup
static void handle_char_select(void) {
    io_clear_screen();
    io_puts("=== CHARACTER CREATION ===\n\n");
    io_puts(" Enter your character name: ");
    io_getline(g.name, sizeof(g.name));

    // Fall back to Hero if the player just pressed Enter
    if (g.name[0] == '\0') {
        g.name[0] = 'H'; g.name[1] = 'e'; g.name[2] = 'r'; g.name[3] = 'o'; g.name[4] = '\0';
    }

    // Pick class (Fighter lowers combat damage, Scout shows puzzle clues)
    io_puts("\n Choose your class:\n");
    io_puts("  [1] Fighter (Tougher in combat)\n");
    io_puts("  [2] Scout   (Sharper instincts on puzzles)\n");
    g.is_fighter = (get_menu_choice(0) == '1') ? 1 : 0;

    // Pick difficulty (scales combat hits and switches puzzle sets)
    io_puts("\n Choose difficulty level:\n");
    io_puts("  [1] Easy\n");
    io_puts("  [2] Hard\n");
    g.is_hard = (get_menu_choice(0) == '2') ? 1 : 0;

    // Reset all player stats and flags for a fresh run in Level 1
    g.health          = asm_health_manager(100, 0);
    g.honor           = asm_honor_manager(0, 0);
    g.inventory       = 0;
    g.saved_inventory = 0;
    g.location        = LOC_HOSPITAL;
    g.story_step      = 0;
    g.branch_flag     = 0;
    g.ending_id       = 0;
    g.death_reason    = "Your Health dropped to 0.";

    g.state = STATE_DIALOGUE; /* start the story by talking to the nurse */
}

// State 3: Map and Inventory Screen
static void handle_map_inv(void) {
    io_clear_screen();
    io_puts("================ CITY MAP & INVENTORY ================\n");
    io_puts(" Legend: [P] = Your Position   * = Key Item Location\n\n");

    // Draw the top row of the map (Hospital and City) with live [P] and * markers
    io_puts("   +-----------------+         +-----------------+\n");
    io_puts("   |  LVL 1:HOSPITAL |-------->|  LVL 2: CITY    |\n");
    io_puts("   |    ");
    io_puts((g.location == LOC_HOSPITAL) ? "[P]" : "   ");
    io_puts("   ");
    io_puts((g.inventory & ITEM_KEYCARD) ? " " : "*"); /* hide star once Keycard is collected */
    io_puts("      |         |    ");
    io_puts((g.location == LOC_CITY) ? "[P]" : "   ");
    io_puts("   ");
    io_puts((g.inventory & ITEM_FORTRESS_KEY) ? " " : "*"); /* hide star once Fortress Key is collected */
    io_puts("      |\n");
    io_puts("   +-----------------+         +--------+--------+\n");
    io_puts("                                        |\n");
    io_puts("                                        v\n");

    // Draw the middle row (Skull Dungeon and Archduke Fortress)
    io_puts("   +-----------------+         +-----------------+\n");
    io_puts("   |  SKULL DUNGEON  |<--------| LVL 3: FORTRESS |\n");
    io_puts("   |    ");
    io_puts((g.location == LOC_DUNGEON) ? "[P]" : "   ");
    io_puts("   ");
    io_puts((g.inventory & ITEM_BONE) ? " " : "*"); /* hide star once Bone is collected */
    io_puts("      |         |       ");
    io_puts((g.location == LOC_FORTRESS) ? "[P]" : "   ");
    io_puts("       |\n");
    io_puts("   +--------+--------+         +--------+--------+\n");
    io_puts("            |                           |\n");
    io_puts("            +------------+--------------+\n");
    io_puts("                         v\n");

    // Draw the final destination (Skull King Palace)
    io_puts("               +-------------------+\n");
    io_puts("               | LVL 4: SKULL KING |\n");
    io_puts("               |    PALACE ");
    io_puts((g.location == LOC_PALACE) ? "[P]" : "   ");
    io_puts("     |\n");
    io_puts("               +-------------------+\n\n");

    // Show the hallway maze layout when the player is in Level 4 so they can navigate the traps
    if (g.location == LOC_PALACE) {
        io_puts(" === PALACE HALLWAY MAZE MAP (O = Safe Tile, X = Trap) ===\n");
        io_puts(" Lanes: Left = 1 | Center = 2 | Right = 3\n");
        if (!g.is_hard) {
            io_puts("   Row 1 (Start):  [1: X]   [2: X]   [3: O]\n");
            io_puts("   Row 2:          [1: X]   [2: O]   [3: X]\n");
            io_puts("   Row 3 (Door):   [1: O]   [2: X]   [3: X]\n\n");
        } else {
            io_puts("   Row 1 (Start):  [1: X]   [2: O]   [3: X]\n");
            io_puts("   Row 2:          [1: X]   [2: X]   [3: O]\n");
            io_puts("   Row 3:          [1: O]   [2: X]   [3: X]\n");
            io_puts("   Row 4:          [1: X]   [2: X]   [3: O]\n");
            io_puts("   Row 5 (Door):   [1: X]   [2: O]   [3: X]\n\n");
        }
    }

    // List every item flag currently set in the inventory bitmask
    io_puts(" INVENTORY ITEMS:\n");
    if (g.inventory == 0) {
        io_puts("  (Empty)\n");
    } else {
        if (g.inventory & ITEM_KNIFE)        io_puts("  * Rusty Knife\n");
        if (g.inventory & ITEM_CITY_MAP)     io_puts("  * City Map\n");
        if (g.inventory & ITEM_POTION)       io_puts("  * Healing Potion\n");
        if (g.inventory & ITEM_KEYCARD)      io_puts("  * Hospital Keycard\n");
        if (g.inventory & ITEM_FORTRESS_KEY) io_puts("  * Fortress Key\n");
        if (g.inventory & ITEM_BONE)         io_puts("  * Sharpened Bone\n");
    }

    io_puts("\n Health: ");
    io_put_int(g.health);
    io_puts("/100 | Honor: ");
    io_put_int(g.honor);
    io_puts("\n\n Press Enter to return to the game...");
    wait_for_enter(0);
    g.state = g.return_state; /* resume whichever state opened the map */
}

// State 4: Talking to Characters
static void handle_dialogue(void) {
    print_hud();

    if (g.location == LOC_HOSPITAL && g.story_step == 0) {
        // Opening scene with the injured nurse in Level 1
        io_puts("\n[LEVEL 1: THE RUINED HOSPITAL]\n");
        io_puts("You wake up from a 9 month coma in a dark, crumbling hospital ward.\n");
        io_puts("An injured nurse grabs your sleeve and whispers:\n");
        io_puts("  \"The Skull King raided the city and took your family to his Palace.\n");
        io_puts("   Grab supplies from this room and unlock the exit keypad.\"\n\n");
        io_puts("Press Enter to examine the room...");
        wait_for_enter(0);
        g.story_step = 1;
        g.state = STATE_EXPLORE; /* move to supply choice */
    } else if (g.location == LOC_CITY && g.story_step == 1) {
        // Level 2 main streets choice between fighting bandits or helping survivors
        io_puts("\n[MAIN STREETS ENCOUNTER]\n");
        io_puts("A bandit gang blocks the road next to injured city survivors.\n");
        io_puts("  [1] Fight the gang leader and take the Fortress Key\n");
        io_puts("  [2] Help the injured city survivors\n");
        char c = get_menu_choice(1);
        if (c == 'M') { g.return_state = STATE_DIALOGUE; g.state = STATE_MAP_INV; return; }

        if (c == '1') {
            int32_t dmg = asm_calc_damage(20, g.is_hard, g.is_fighter); /* compute fight damage in assembly */
            io_puts("\nYou charge the gang leader and win a brutal street fight!\n");
            apply_health(-dmg);
            apply_honor(-2);
            g.inventory |= ITEM_FORTRESS_KEY;
            io_puts("  [Item Gained] Fortress Key\n");
        } else {
            io_puts("\nYou shield the survivors and share your supplies. Grateful, they patch\n");
            io_puts("your wounds and hand you a stolen Fortress Key!\n");
            apply_health(20);
            apply_honor(2);
            g.inventory |= ITEM_FORTRESS_KEY;
            io_puts("  [Item Gained] Fortress Key\n");
        }

        // Only continue to the puzzle if the player survived the encounter
        if (g.state != STATE_GAME_OVER) {
            g.story_step = 2; /* move on to the city gate riddle */
            g.state = STATE_PUZZLE;
        }
    }
}

// State 2: Exploring a Room (main hub between encounters and puzzles)
static void handle_explore(void) {
    print_hud();
    char c;

    // Level 1: Choose how to gather starting gear
    if (g.location == LOC_HOSPITAL && g.story_step == 1) {
        io_puts("\n[HOSPITAL WARD: GATHER SUPPLIES]\n");
        io_puts("How do you gather supplies before heading out?\n");
        io_puts("  [1] Search the fallen guard's body\n");
        io_puts("  [2] Smash open the locked medicine cabinet\n");
        c = get_menu_choice(1);
        if (c == 'M') { g.return_state = STATE_EXPLORE; g.state = STATE_MAP_INV; return; }

        if (c == '1') {
            g.inventory |= (ITEM_KNIFE | ITEM_CITY_MAP);
            g.branch_flag = 0; /* hallway guard path */
            io_puts("\nYou found a Rusty Knife and the City Map! (Press M anytime to view Map)\n");
        } else {
            g.inventory |= (ITEM_POTION | ITEM_CITY_MAP);
            g.branch_flag = 1; /* alleyway drone path */
            io_puts("\nYou smash the glass, grabbing a Healing Potion and the City Map, but cut your hand!\n");
            apply_health(-10);
            apply_honor(-1);
        }
        if (g.state != STATE_GAME_OVER) {
            g.story_step = 2;
            g.state = STATE_COMBAT_STEALTH;
        }
        return;
    }

    // Level 2: Show city artwork and pick streets or sewers route
    if (g.location == LOC_CITY && g.story_step == 0) {
        io_puts(ART_CITY); /* print city banner from Flash */
        io_puts("\n[LEVEL 2: THE RUINED CITY]\n");
        io_puts("You step outside into the ruined city. The Archduke's Fortress looms ahead.\n");
        io_puts("Which path do you take through the city blockade?\n");
        io_puts("  [1] Walk the main streets\n");
        io_puts("  [2] Enter the underground sewers\n");
        c = get_menu_choice(1);
        if (c == 'M') { g.return_state = STATE_EXPLORE; g.state = STATE_MAP_INV; return; }

        if (c == '1') {
            g.branch_flag = 0; /* surface route */
            g.story_step = 1;
            g.state = STATE_DIALOGUE;
        } else {
            g.branch_flag = 1; /* sewer route */
            g.story_step = 1;
            g.state = STATE_COMBAT_STEALTH;
        }
        return;
    }

    // Level 3: Pick Front Gates or Back Walls approach to the fortress
    if (g.location == LOC_FORTRESS && g.story_step == 0) {
        io_puts("\n[LEVEL 3: THE ARCHDUKE'S FORTRESS]\n");
        io_puts("You reach the fortress guarding the path to the Skull King's Palace.\n");
        io_puts("How do you breach the fortress?\n");
        io_puts("  [1] Approach the Front Gates\n");
        io_puts("  [2] Scale the Back Walls\n");
        c = get_menu_choice(1);
        if (c == 'M') { g.return_state = STATE_EXPLORE; g.state = STATE_MAP_INV; return; }

        g.branch_flag = (c == '2') ? 1 : 0; /* 0 = front gates, 1 = back walls */
        g.story_step = 1;
        g.state = STATE_COMBAT_STEALTH;
        return;
    }

    // Level 4: Introduce the trapped palace hallway before entering Puzzle 3
    if (g.location == LOC_PALACE && g.story_step == 0) {
        io_puts("\n[LEVEL 4: THE SKULL KING'S PALACE]\n");
        io_puts("You stand inside the cold marble corridor leading to the Throne Room.\n");
        io_puts("Pressure plate floor traps line the hallway ahead!\n");
        io_puts("Press Enter to begin the Hallway Trap Maze (or M to view the Maze Map)...");
        c = wait_for_enter(1);
        if (c == 'M') { g.return_state = STATE_EXPLORE; g.state = STATE_MAP_INV; return; }

        g.story_step = 1;
        g.state = STATE_PUZZLE;
        return;
    }
}

// State 6: Combat and Stealth Encounters
static void handle_combat_stealth(void) {
    print_hud();
    char c;

    // Level 1 encounter (either Skull Guard or security drones)
    if (g.location == LOC_HOSPITAL) {
        if (g.branch_flag == 0) {
            io_puts("\n[HOSPITAL HALLWAY]\n");
            io_puts("A Skull Guard patrols the exit hallway.\n");
            io_puts("  [1] Attack the guard with your Knife\n");
            io_puts("  [2] Convince the guard to surrender peacefully\n");
            c = get_menu_choice(1);
            if (c == 'M') { g.return_state = STATE_COMBAT_STEALTH; g.state = STATE_MAP_INV; return; }

            if (c == '1') {
                int32_t dmg = asm_calc_damage(15, g.is_hard, g.is_fighter);
                io_puts("\nYou ambush the guard and take his Keycard!\n");
                apply_health(-dmg);
                apply_honor(-2);
            } else {
                io_puts("\nYou bluff that reinforcements are outside. He drops his Keycard and runs!\n");
                apply_honor(1);
            }
            g.inventory |= ITEM_KEYCARD; /* mark keycard collected */
        } else {
            io_puts("\n[HOSPITAL ALLEYWAY]\n");
            io_puts("Security drones lock onto you in the alley!\n");
            io_puts("  [1] Smash the drones barehanded\n");
            io_puts("  [2] Shut off the wall power box and sprint past\n");
            c = get_menu_choice(1);
            if (c == 'M') { g.return_state = STATE_COMBAT_STEALTH; g.state = STATE_MAP_INV; return; }

            if (c == '1') {
                int32_t dmg = asm_calc_damage(25, g.is_hard, g.is_fighter);
                io_puts("\nYou smash the drones to pieces, taking harsh electrical burns!\n");
                apply_health(-dmg);
            } else {
                io_puts("\nYou cut the breaker and slip past the disabled drones cleanly!\n");
                apply_honor(1);
            }
            g.inventory |= ITEM_KEYCARD; /* mark keycard collected */
        }

        if (g.state != STATE_GAME_OVER) {
            g.story_step = 3; /* head to Puzzle 1 */
            g.state = STATE_PUZZLE;
        }
        return;
    }

    // Level 2 sewer encounter (sneak past or get captured into the dungeon)
    if (g.location == LOC_CITY) {
        io_puts("\n[UNDERGROUND SEWERS]\n");
        io_puts("A massive toxic sewer monster blocks the main drainage pipe!\n");
        io_puts("  [1] Use your City Map to sneak around it toward the valves\n");
        io_puts("  [2] Attack the monster head on\n");
        c = get_menu_choice(1);
        if (c == 'M') { g.return_state = STATE_COMBAT_STEALTH; g.state = STATE_MAP_INV; return; }

        if (c == '1') {
            io_puts("\nUsing your City Map, you slip past the beast toward the pressure valves.\n");
            apply_honor(1);
            g.story_step = 2;
            g.state = STATE_PUZZLE; /* head to sewer valves puzzle */
        } else {
            int32_t dmg = asm_calc_damage(30, g.is_hard, g.is_fighter);
            io_puts("\nToxic fumes overwhelm you during the fight! Patrol guards drag you away!\n");
            apply_health(-dmg);
            apply_honor(-1);
            if (g.state != STATE_GAME_OVER) {
                g.saved_inventory = g.inventory; /* back up items before capture */
                g.inventory = 0;                 /* confiscate gear in the cell */
                g.location = LOC_DUNGEON;
                g.state = STATE_DUNGEON;
            }
        }
        return;
    }

    // Level 3 fortress encounter (Front Gates or Back Walls)
    if (g.location == LOC_FORTRESS) {
        if (g.branch_flag == 0) {
            io_puts("\n[FORTRESS FRONT GATES]\n");
            io_puts("The Archduke's Elite Guards stand watch at the iron portcullis.\n");
            io_puts("  [1] Charge the gates and fight through the guards\n");
            io_puts("  [2] Bribe the guards with supplies to walk right in\n");
            io_puts("  [3] Try to retreat and hide in the shadows\n");
            c = get_menu_choice(1);
            if (c == 'M') { g.return_state = STATE_COMBAT_STEALTH; g.state = STATE_MAP_INV; return; }

            if (c == '1') {
                int32_t dmg = asm_calc_damage(30, g.is_hard, g.is_fighter);
                io_puts("\nYou battle past the elite guards and kick open the palace doors!\n");
                apply_health(-dmg);
                apply_honor(-2);
                if (g.state != STATE_GAME_OVER) {
                    g.location = LOC_PALACE;
                    g.story_step = 0;
                    g.state = STATE_EXPLORE;
                }
            } else if (c == '2') {
                io_puts("\nThe corrupt guards pocket your bribe and unlock the inner gate.\n");
                apply_honor(-1);
                g.location = LOC_PALACE;
                g.story_step = 0;
                g.state = STATE_EXPLORE;
            } else {
                // Getting caught sends the player to the Skull Dungeon sub route
                int32_t dmg = asm_calc_damage(20, g.is_hard, g.is_fighter);
                io_puts("\nYou are surrounded in the courtyard and thrown into the Skull Dungeon!\n");
                apply_health(-dmg);
                apply_honor(-1);
                if (g.state != STATE_GAME_OVER) {
                    g.saved_inventory = g.inventory;
                    g.inventory = 0;
                    g.location = LOC_DUNGEON;
                    g.state = STATE_DUNGEON;
                }
            }
        } else {
            io_puts("\n[FORTRESS BACK WALLS]\n");
            io_puts("You scale the stone wall, but a tower guard spots your shadow!\n");
            io_puts("  [1] Ambush and disarm the tower guard quietly\n");
            io_puts("  [2] Crawl through the hidden drainage pipe unseen\n");
            io_puts("  [3] Jump into the moat to hide\n");
            c = get_menu_choice(1);
            if (c == 'M') { g.return_state = STATE_COMBAT_STEALTH; g.state = STATE_MAP_INV; return; }

            if (c == '1' || c == '2') {
                io_puts("\nYou slip past the fortress perimeter cleanly and reach the Palace!\n");
                apply_honor(1);
                g.location = LOC_PALACE;
                g.story_step = 0;
                g.state = STATE_EXPLORE;
            } else {
                int32_t dmg = asm_calc_damage(15, g.is_hard, g.is_fighter);
                io_puts("\nAn underwater iron grate traps you! Guards drag you to the Dungeon!\n");
                apply_health(-dmg);
                if (g.state != STATE_GAME_OVER) {
                    g.saved_inventory = g.inventory;
                    g.inventory = 0;
                    g.location = LOC_DUNGEON;
                    g.state = STATE_DUNGEON;
                }
            }
        }
    }
}

// State 5: Puzzle Challenges (Easy and Hard versions checked in assembly)
static void handle_puzzle(void) {
    print_hud();
    int32_t ans = 0;
    int32_t solved = 0;

    // Puzzle 1: Hospital Keypad
    if (g.location == LOC_HOSPITAL) {
        io_puts("\n[PUZZLE 1: HOSPITAL ELECTRONIC KEYPAD LOCK]\n");
        while (!solved && g.health > 0) {
            if (!g.is_hard) {
                io_puts(" EASY MODE: A scratched note by the door reads:\n");
                io_puts("   \"The PIN is the first four even digits in ascending order.\"\n");
                if (!g.is_fighter) io_puts(" (Scout Instinct: Start at 2 and count by twos.)\n");
                io_puts(" Enter the 4 digit PIN (or M for Map): ");
                if (!read_puzzle_input(&ans)) {
                    g.return_state = STATE_PUZZLE;
                    g.state = STATE_MAP_INV;
                    return;
                }
                solved = asm_verify_code(ans, 2468); /* check answer in assembly */
            } else {
                io_puts(" HARD MODE: A doctor's riddle is etched beside the keypad:\n");
                io_puts("   * The 1st digit is 3.\n");
                io_puts("   * The 2nd digit is double the 1st digit.\n");
                io_puts("   * The 3rd digit is the sum of the 1st and 2nd digits.\n");
                io_puts("   * The 4th digit is 1 less than the 3rd digit.\n");
                if (!g.is_fighter) io_puts(" (Scout Instinct: Solve one clue at a time from left to right.)\n");
                io_puts(" Enter the 4 digit PIN (or M for Map): ");
                if (!read_puzzle_input(&ans)) {
                    g.return_state = STATE_PUZZLE;
                    g.state = STATE_MAP_INV;
                    return;
                }
                solved = asm_verify_code(ans, 3698); /* check answer in assembly */
            }

            if (solved) {
                io_puts("\n *CLICK!* The Hospital exit unlocks! Moving to Level 2...\n");
                g.location = LOC_CITY;
                g.story_step = 0;
                g.state = STATE_EXPLORE;
            } else {
                io_puts(" Wrong code! The keypad shocks you!\n");
                g.death_reason = "Electrocuted by the Hospital Keypad Lock.";
                apply_health(-15);
            }
        }
        return;
    }

    // Puzzle 2: City Gate Riddle (streets) or Sewer Valves (sewers)
    if (g.location == LOC_CITY) {
        if (g.branch_flag == 0) {
            io_puts("\n[PUZZLE 2A: CITY GATE RIDDLE]\n");
            while (!solved && g.health > 0) {
                if (!g.is_hard) {
                    io_puts(" EASY MODE: \"The more of me you take, the more you leave behind. What am I?\"\n");
                    io_puts("  [1] Gold   [2] Footsteps   [3] Shadows   [4] Time\n");
                    io_puts(" Enter choice 1 to 4 (or M for Map): ");
                    if (!read_puzzle_input(&ans)) {
                        g.return_state = STATE_PUZZLE;
                        g.state = STATE_MAP_INV;
                        return;
                    }
                    solved = asm_verify_code(ans, 2);
                } else {
                    io_puts(" HARD MODE: The iron gate inscription asks:\n");
                    io_puts("   \"I run yet never walk, have a mouth yet never talk,\n");
                    io_puts("    have a head yet never weep, and have a bed yet never sleep.\n");
                    io_puts("    What am I?\"\n");
                    io_puts("  [1] A Clock   [2] A River   [3] A Shadow   [4] A Storm\n");
                    if (!g.is_fighter) io_puts(" (Scout Instinct: Think of a feature in nature with a mouth and bed.)\n");
                    io_puts(" Enter choice 1 to 4 (or M for Map): ");
                    if (!read_puzzle_input(&ans)) {
                        g.return_state = STATE_PUZZLE;
                        g.state = STATE_MAP_INV;
                        return;
                    }
                    solved = asm_verify_code(ans, 2);
                }

                if (solved) {
                    io_puts("\n Correct! The City Gate opens toward the Archduke's Fortress!\n");
                    g.location = LOC_FORTRESS;
                    g.story_step = 0;
                    g.state = STATE_EXPLORE;
                } else {
                    io_puts(" Incorrect! A gate dart grazes you!\n");
                    g.death_reason = "Struck down by the City Gate defense trap.";
                    apply_health(-15);
                }
            }
        } else {
            io_puts("\n[PUZZLE 2B: SEWER GAS VALVES]\n");
            while (!solved && g.health > 0) {
                if (!g.is_hard) {
                    io_puts(" EASY MODE: Three valves are labeled 1, 2, and 3.\n");
                    io_puts(" A faded plaque reads: \"Open the highest first, then the lowest, then the middle.\"\n");
                    io_puts(" Enter the 3 digit valve order (or M for Map): ");
                    if (!read_puzzle_input(&ans)) {
                        g.return_state = STATE_PUZZLE;
                        g.state = STATE_MAP_INV;
                        return;
                    }
                    solved = asm_verify_code(ans, 312);
                } else {
                    io_puts(" HARD MODE: Four valves (1 to 4) control the toxic vent. Deduce the order:\n");
                    io_puts("   * Valve 4 must be opened right after Valve 2.\n");
                    io_puts("   * Valve 1 is opened very last.\n");
                    io_puts("   * Valve 3 is opened before Valve 2.\n");
                    if (!g.is_fighter) io_puts(" (Scout Instinct: Place Valve 1 at the end, then order 3 then 2 then 4.)\n");
                    io_puts(" Enter the 4 digit valve order (or M for Map): ");
                    if (!read_puzzle_input(&ans)) {
                        g.return_state = STATE_PUZZLE;
                        g.state = STATE_MAP_INV;
                        return;
                    }
                    solved = asm_verify_code(ans, 3241);
                }

                if (solved) {
                    io_puts("\n Gas cleared! You climb out beneath the Archduke's Fortress!\n");
                    g.location = LOC_FORTRESS;
                    g.story_step = 0;
                    g.state = STATE_EXPLORE;
                } else {
                    io_puts(" Toxic gas bursts out!\n");
                    g.death_reason = "Overcome by toxic sewer gas.";
                    apply_health(-20);
                }
            }
        }
        return;
    }

    // Puzzle 3: Level 4 Trapped Hallway Maze (player opens map to see safe tiles)
    if (g.location == LOC_PALACE) {
        io_puts("\n[PUZZLE 3: THE TRAPPED THRONE HALLWAY MAZE]\n");
        io_puts(" Floor tiles are split into 3 lanes: Left=1, Center=2, Right=3.\n");
        io_puts(" TIP: Type M to open your Map and inspect the safe path (O) vs traps (X)!\n");

        while (!solved && g.health > 0) {
            if (!g.is_hard) {
                io_puts("\n EASY MODE: Cross all 3 rows from Start to Door.\n");
                io_puts(" Enter the 3 step lane path (e.g. 123) or M for Map: ");
                if (!read_puzzle_input(&ans)) {
                    g.return_state = STATE_PUZZLE;
                    g.state = STATE_MAP_INV;
                    return;
                }
                solved = asm_verify_code(ans, 321); /* matches the 3 row Easy maze map */
            } else {
                io_puts("\n HARD MODE: Cross all 5 rows from Start to Door.\n");
                io_puts(" Enter the 5 step lane path (e.g. 12321) or M for Map: ");
                if (!read_puzzle_input(&ans)) {
                    g.return_state = STATE_PUZZLE;
                    g.state = STATE_MAP_INV;
                    return;
                }
                solved = asm_verify_code(ans, 23132); /* matches the 5 row Hard maze map */
            }

            if (solved) {
                io_puts("\n You cross the trapped hallway safely and push open the Throne Room!\n");
                g.state = STATE_FINAL_BOSS; /* move to the final confrontation */
            } else {
                io_puts(" *SNAP!* You stepped on a floor trap! (Type M to check the Maze Map!)\n");
                g.death_reason = "Killed by floor traps in the Skull King's Hallway.";
                apply_health(-20);
            }
        }
    }
}

// State 7: The Skull Dungeon (capture escape route)
static void handle_dungeon(void) {
    print_hud();
    io_puts("\n[SUB ROUTE: THE SKULL DUNGEON]\n");
    io_puts("You wake up in a cold iron cell with all your items confiscated.\n");
    io_puts("How do you attempt a jailbreak?\n");
    io_puts("  [1] Grab a sharpened bone to pick the lock\n");
    io_puts("  [2] Pretend to be sick to lure the cell guard inside\n");
    char c1 = get_menu_choice(1);
    if (c1 == 'M') { g.return_state = STATE_DUNGEON; g.state = STATE_MAP_INV; return; }

    if (c1 == '1') {
        // Lockpick route: pick up the bone item and sneak or fight the guard
        g.inventory |= ITEM_BONE;
        io_puts("\nThe cell door clicks open! A guard is asleep by the gear chest.\n");
        io_puts("  [1] Attack the sleeping guard and take your gear\n");
        io_puts("  [2] Crawl through the air vent to grab your gear silently\n");
        char c2 = get_menu_choice(0);
        if (c2 == '1') {
            apply_health(-10);
            apply_honor(-2);
        } else {
            apply_health(10);
            apply_honor(1);
        }
    } else {
        // Trick route: trap the jailer or trigger the fatal alarm
        io_puts("\nThe jailer unlocks the cell and steps inside to check on you!\n");
        io_puts("  [1] Shove him inside, lock the cell, and grab your gear\n");
        io_puts("  [2] Fight him barehanded in the hallway\n");
        char c2 = get_menu_choice(0);
        if (c2 == '1') {
            apply_health(15);
            apply_honor(2);
        } else {
            io_puts("\nThe jailer hits the wall alarm! Dungeon guards flood the room!\n");
            g.death_reason = "Executed after triggering the Skull Dungeon alarm.";
            apply_health(-100); /* instant defeat */
            return;
        }
    }

    // Restore confiscated gear and climb into Level 4
    if (g.state != STATE_GAME_OVER) {
        g.inventory |= g.saved_inventory; /* give the player back their old items */
        io_puts("\nYou recovered your gear and climbed straight into the Skull King's Palace!\n");
        g.location = LOC_PALACE;
        g.story_step = 0;
        g.state = STATE_EXPLORE;
    }
}

// State 8: Final Boss and Honor Check
static void handle_final_boss(void) {
    io_clear_screen();
    io_puts(ART_SKULL_KING); /* print Skull King banner from Flash */
    print_hud();

    io_puts("\n[THE THRONE ROOM: FINAL HONOR CHECK]\n");
    io_puts("Your family is chained above a blazing fire pit. The Skull King rises!\n\n");

    // Branch the finale based on whether total honor is non negative or negative
    if (g.honor >= 0) {
        io_puts(" >> HIGH HONOR PATH UNLOCKED! <<\n");
        io_puts(" The Palace Guards respect your mercy and step back for a fair 1 on 1 duel!\n");
        apply_health(25);
        io_puts("\n After an intense clash, you disarm the Skull King! Choose his fate:\n");
        io_puts("  [1] Defeat and lock up the Skull King\n");
        io_puts("  [2] Slay the Skull King and claim his crown\n");
        io_puts("  [3] Offer a blood pact alliance to rule together\n");
        char c = get_menu_choice(0);
        if (c == '1') {
            apply_honor(2);
            g.ending_id = 1; /* True Hero ending */
        } else if (c == '2') {
            apply_honor(-2);
            g.ending_id = 2; /* Dark King ending */
        } else {
            apply_honor(-3);
            g.ending_id = 3; /* Corrupted Ruler ending */
        }
        g.state = STATE_WIN;
    } else {
        io_puts(" >> LOW HONOR PATH TRIGGERED! <<\n");
        io_puts(" Your ruthless reputation terrifies the guards, so the whole army attacks you!\n");
        apply_health(-30);
        if (g.state == STATE_GAME_OVER) {
            g.death_reason = "Overwhelmed by the Skull King's army in the Throne Room.";
            return;
        }
        io_puts("\n You are surrounded! Make your final stand:\n");
        io_puts("  [1] Trigger the Throne Room trapdoor\n");
        io_puts("  [2] Surrender yourself in exchange for your family's freedom\n");
        io_puts("  [3] Fight the entire army alone\n");
        char c = get_menu_choice(0);
        if (c == '1') {
            g.ending_id = 4; /* Survivor ending */
            g.state = STATE_WIN;
        } else if (c == '2') {
            g.ending_id = 5; /* Captive Servant ending */
            g.state = STATE_WIN;
        } else {
            g.death_reason = "You fought the entire Skull Army alone and fell in battle.";
            apply_health(-100); /* instant defeat */
        }
    }
}

// State 9: Win Screen
static void handle_win(void) {
    io_puts(ART_WIN); /* print victory banner from Flash */
    io_puts("\n CONGRATULATIONS, ");
    io_puts(g.name);
    io_puts("! YOU COMPLETED PIXIL MAZE: DUNGEONS ESCAPE!\n\n");

    // Print the matching epilogue for whichever of the 5 endings the player earned
    switch (g.ending_id) {
        case 1:
            io_puts(" [ENDING 1: THE TRUE HERO]\n");
            io_puts(" You shattered the Skull King's staff, freed your family, and restored peace!\n");
            break;
        case 2:
            io_puts(" [ENDING 2: THE DARK KING]\n");
            io_puts(" Your family is safe, but you placed the cursed Skull Crown on your own head.\n");
            break;
        case 3:
            io_puts(" [ENDING 3: THE CORRUPTED RULER]\n");
            io_puts(" You forged a dark alliance with the Skull King, sparing your family in shadow.\n");
            break;
        case 4:
            io_puts(" [ENDING 4: THE SURVIVOR]\n");
            io_puts(" You dropped the army through the trapdoor and escaped the burning palace!\n");
            break;
        default:
            io_puts(" [ENDING 5: THE CAPTIVE SERVANT]\n");
            io_puts(" Your family walked free into the dawn while you remained behind in chains.\n");
            break;
    }

    io_puts("\n Final Health: ");
    io_put_int(g.health);
    io_puts("/100 | Final Honor: ");
    io_put_int(g.honor);
    io_puts("\n\n  [1] Play Again (Main Menu)\n  [2] Quit\n");
    g.state = (get_menu_choice(0) == '1') ? STATE_MAIN_MENU : STATE_QUIT;
}

// State 10: Game Over Screen
static void handle_game_over(void) {
    io_puts(ART_GAME_OVER); /* print defeat banner from Flash */
    io_puts("\n Cause of Defeat: ");
    io_puts(g.death_reason);
    io_puts("\n Final Honor: ");
    io_put_int(g.honor);
    io_puts("\n\n  [1] Try Again (Main Menu)\n  [2] Quit\n");
    g.state = (get_menu_choice(0) == '1') ? STATE_MAIN_MENU : STATE_QUIT;
}

// Main game loop using a flat switch state machine to prevent stack overflow
int main(void) {
    io_init();                  /* initialize USART2 at 115200 baud */
    g.state = STATE_MAIN_MENU;  /* start on the main menu */

    // Keep dispatching the active state until the player chooses Quit
    while (g.state != STATE_QUIT) {
        switch (g.state) {
            case STATE_MAIN_MENU:      handle_main_menu();      break;
            case STATE_CHAR_SELECT:    handle_char_select();    break;
            case STATE_EXPLORE:        handle_explore();        break;
            case STATE_MAP_INV:        handle_map_inv();        break;
            case STATE_DIALOGUE:       handle_dialogue();       break;
            case STATE_PUZZLE:         handle_puzzle();         break;
            case STATE_COMBAT_STEALTH: handle_combat_stealth(); break;
            case STATE_DUNGEON:        handle_dungeon();        break;
            case STATE_FINAL_BOSS:     handle_final_boss();     break;
            case STATE_WIN:            handle_win();            break;
            case STATE_GAME_OVER:      handle_game_over();      break;
            default:                   g.state = STATE_QUIT;    break;
        }
    }

    io_puts("\nThank you for playing Pixil Maze: Dungeons Escape!\n");
    return 0;
}
