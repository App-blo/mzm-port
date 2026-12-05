#ifndef PC_RANDO_H
#define PC_RANDO_H

/*
 * Randomizer: shuffles the items of a new game (RANDOM difficulty) from a seed, so that the game
 * can always be finished. The item logic comes from MZMR (pc_rando_logic.c).
 * This header must not include the game's headers.
 */

#include <stdint.h>
#include "pc_rando_logic_keys.h"

/* Items, as the randomizer knows them */
enum PcRandoItem {
    PC_RANDO_ITEM_ENERGY,
    PC_RANDO_ITEM_MISSILE,
    PC_RANDO_ITEM_SUPER,
    PC_RANDO_ITEM_POWER,
    PC_RANDO_ITEM_LONG,
    PC_RANDO_ITEM_CHARGE,
    PC_RANDO_ITEM_ICE,
    PC_RANDO_ITEM_WAVE,
    PC_RANDO_ITEM_PLASMA,
    PC_RANDO_ITEM_BOMB,
    PC_RANDO_ITEM_VARIA,
    PC_RANDO_ITEM_GRAVITY,
    PC_RANDO_ITEM_MORPH,
    PC_RANDO_ITEM_SPEED,
    PC_RANDO_ITEM_HI,
    PC_RANDO_ITEM_SCREW,
    PC_RANDO_ITEM_SPACE,
    PC_RANDO_ITEM_GRIP,
    PC_RANDO_ITEM_COUNT
};

#define PC_RANDO_ITEM_IS_TANK(item) ((item) <= PC_RANDO_ITEM_POWER)

#define PC_RANDO_LOCATION_COUNT 100

/* What a new game shuffles */
enum PcRandoPool {
    PC_RANDO_POOL_ALL,        /* Abilities and tanks together */
    PC_RANDO_POOL_SEPARATE,   /* Abilities among the abilities' places, tanks among the tanks' */
    PC_RANDO_POOL_ABILITIES,  /* Only the abilities */
    PC_RANDO_POOL_TANKS,      /* Only the tanks */
    PC_RANDO_POOL_COUNT
};

/* ---- Logic data (pc_rando_logic.c) ---- */

enum PcRandoReqOp {
    PC_RANDO_REQ_AND,      /* All of the children (count, first entry of gPcRandoReqChildren) */
    PC_RANDO_REQ_OR,       /* Any of the children */
    PC_RANDO_REQ_KEY,      /* A key, count times */
    PC_RANDO_REQ_NOT_KEY,  /* Not a key */
};

struct PcRandoReq {
    uint8_t op;
    uint8_t count;
    uint16_t arg;
};

enum PcRandoNodeType {
    PC_RANDO_NODE_PLAIN,
    PC_RANDO_NODE_REQUIREMENT,  /* Entering it needs its requirement */
    PC_RANDO_NODE_LOCATION,     /* An item location (arg) */
    PC_RANDO_NODE_EVENT,        /* Reaching it gives a key (arg) */
};

#define PC_RANDO_NO_REQ 0xFFFF

struct PcRandoNode {
    uint8_t type;
    uint8_t arg;
    uint16_t req;
    uint16_t firstEdge;
    uint16_t edgeCount;
};

struct PcRandoLocation {
    const char* name;
    uint8_t area;
    uint8_t room;
    uint8_t mapX;
    uint8_t mapY;
    uint8_t item;      /* Item of the original game */
    uint8_t hidden;    /* A tank hidden in a block */
    uint16_t node;
};

extern const char* const gPcRandoKeyNames[PC_RANDO_KEY_COUNT];
extern const uint16_t gPcRandoCustomKeyReqs[PC_RANDO_CUSTOM_KEY_COUNT];
extern const struct PcRandoReq gPcRandoReqs[];
extern const uint16_t gPcRandoReqChildren[];
extern const struct PcRandoNode gPcRandoNodes[PC_RANDO_NODE_COUNT];
extern const uint16_t gPcRandoEdges[];
extern const struct PcRandoLocation gPcRandoLocations[PC_RANDO_LOCATION_COUNT];
extern const uint16_t gPcRandoStartNode;
extern const uint16_t gPcRandoFinishNode;

/* ---- Randomizer (pc_rando.c) ---- */

/*
 * Places the items of a seed: placement[location] = item. Returns 1 on success.
 * The same seed and pool always give the same placement.
 */
/* The logic of the next generations: whether the hint statues stand (default: seated) */
void PcRandoSetHintStatues(int standing);
int PcRandoGenerate(uint32_t seed, int pool, uint8_t placement[PC_RANDO_LOCATION_COUNT]);

/* Whether the game can be finished with a placement (used to check the generator) */
int PcRandoIsBeatable(const uint8_t placement[PC_RANDO_LOCATION_COUNT]);
// Testing: with MZM_RANDO_SPOILER set, writes the placement to stderr
void PcRandoPrintSpoiler(uint32_t seed, int pool, const uint8_t placement[PC_RANDO_LOCATION_COUNT]);
// Testing: with MZM_RANDO_SPOILER set, writes each tank block a room load changes to stderr
void PcRandoTraceBlock(int x, int y, int location, int item);
// Testing: MZM_RANDO_FORCE=location:item,... changes the placement
void PcRandoTestOverride(uint8_t placement[PC_RANDO_LOCATION_COUNT]);

#endif /* PC_RANDO_H */
