/*
 * Randomizer: item placement.
 *
 * The logic (pc_rando_logic.c) is a graph of one-way connections. Some nodes need a requirement
 * to be entered, some are item locations and some give an event. What can be reached is found
 * by walking the graph from the start with the keys owned, taking the items and events met on the
 * way, until nothing new is found.
 *
 * Items are placed by "assumed fill": each item goes to a random empty location that can be
 * reached while owning every item not placed yet. Once all are placed, every location an item
 * needs can be reached before it, so the game can be finished.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pc_rando.h"

/* Whether the hint statues stand (MZMR's "Chozo Statue Hints"): then their passages start closed */
static int sHintStatues;

void PcRandoSetHintStatues(int standing)
{
    sHintStatues = standing != 0;
}

/* Settings of the logic (no tricks): the unknown items work as soon as they are collected */
static int PcRandoSettingValue(int key)
{
    if (key == PC_RANDO_KEY_SETTING_CHOZO_STATUE_HINTS)
        return sHintStatues;
    return key == PC_RANDO_KEY_SETTING_OBTAIN_UNKNOWN_ITEMS;
}

/* ---- Random numbers (xorshift32, the same everywhere for the same seed) ---- */

static uint32_t sRandomState;

static void PcRandoSeed(uint32_t seed)
{
    /* Mix the seed, xorshift needs a non zero state */
    seed ^= 0x9E3779B9u;
    seed *= 0x85EBCA6Bu;
    seed ^= seed >> 13;
    sRandomState = seed != 0 ? seed : 1;
}

static uint32_t PcRandoNext(void)
{
    uint32_t x = sRandomState;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    sRandomState = x;
    return x;
}

static int PcRandoRange(int count)
{
    return (int)(PcRandoNext() % (uint32_t)count);
}

/* ---- Logic ---- */

static int PcRandoEval(uint16_t index, const int* keys);

static int PcRandoKeyCount(int key, const int* keys)
{
    if (key >= PC_RANDO_FIRST_CUSTOM_KEY)
        return PcRandoEval(gPcRandoCustomKeyReqs[key - PC_RANDO_FIRST_CUSTOM_KEY], keys);
    if (key >= PC_RANDO_KEY_SETTING_ICE_BEAM_NOT_REQUIRED)
        return PcRandoSettingValue(key);
    return keys[key];
}

static int PcRandoEval(uint16_t index, const int* keys)
{
    const struct PcRandoReq* req = &gPcRandoReqs[index];
    int i;

    switch (req->op)
    {
        case PC_RANDO_REQ_AND:
            for (i = 0; i < req->count; i++)
                if (!PcRandoEval(gPcRandoReqChildren[req->arg + i], keys))
                    return 0;
            return 1;

        case PC_RANDO_REQ_OR:
            for (i = 0; i < req->count; i++)
                if (PcRandoEval(gPcRandoReqChildren[req->arg + i], keys))
                    return 1;
            return req->count == 0;

        case PC_RANDO_REQ_KEY:
            return PcRandoKeyCount(req->arg, keys) >= req->count;

        case PC_RANDO_REQ_NOT_KEY:
            return PcRandoKeyCount(req->arg, keys) == 0;
    }
    return 0;
}

/*
 * Walks the graph: reachable[node] is set for every node that can be reached. keys holds the keys
 * owned beforehand and gets those found. Items found are those of placement (0xFF: none yet).
 */
static void PcRandoSearch(const uint8_t* placement, int* keys, uint8_t* reachable)
{
    static uint16_t stack[PC_RANDO_NODE_COUNT];
    uint8_t collected[PC_RANDO_LOCATION_COUNT];
    int changed = 1;

    memset(collected, 0, sizeof(collected));
    keys[PC_RANDO_KEY_EVENT_GAME_START] = 1;

    while (changed)
    {
        int top = 0;

        changed = 0;
        memset(reachable, 0, PC_RANDO_NODE_COUNT);
        stack[top++] = gPcRandoStartNode;
        reachable[gPcRandoStartNode] = 1;

        while (top > 0)
        {
            const struct PcRandoNode* node = &gPcRandoNodes[stack[--top]];
            int i;

            if (node->type == PC_RANDO_NODE_LOCATION && !collected[node->arg])
            {
                collected[node->arg] = 1;
                if (placement[node->arg] != 0xFF)
                {
                    keys[placement[node->arg]]++;
                    changed = 1;
                }
            }
            else if (node->type == PC_RANDO_NODE_EVENT && keys[node->arg] == 0)
            {
                keys[node->arg] = 1;
                changed = 1;
            }

            for (i = 0; i < node->edgeCount; i++)
            {
                uint16_t next = gPcRandoEdges[node->firstEdge + i];
                const struct PcRandoNode* nextNode = &gPcRandoNodes[next];

                if (reachable[next])
                    continue;
                if (nextNode->req != PC_RANDO_NO_REQ && !PcRandoEval(nextNode->req, keys))
                    continue;
                reachable[next] = 1;
                stack[top++] = next;
            }
        }
    }
}

int PcRandoIsBeatable(const uint8_t placement[PC_RANDO_LOCATION_COUNT])
{
    int keys[PC_RANDO_KEY_COUNT];
    uint8_t reachable[PC_RANDO_NODE_COUNT];

    memset(keys, 0, sizeof(keys));
    PcRandoSearch(placement, keys, reachable);
    return reachable[gPcRandoFinishNode];
}

/* Whether a location of the original game takes part in the shuffle, and may take an item */
static int PcRandoLocationShuffled(int location, int pool)
{
    int tank = PC_RANDO_ITEM_IS_TANK(gPcRandoLocations[location].item);

    if (pool == PC_RANDO_POOL_ABILITIES)
        return !tank;
    if (pool == PC_RANDO_POOL_TANKS)
        return tank;
    return 1;
}

static int PcRandoLocationAccepts(int location, int item, int pool)
{
    const struct PcRandoLocation* loc = &gPcRandoLocations[location];

    /* Abilities and tanks keep to their own kind of places */
    if (pool != PC_RANDO_POOL_ALL)
        return PC_RANDO_ITEM_IS_TANK(loc->item) == PC_RANDO_ITEM_IS_TANK(item);
    return 1;
}

static int PcRandoTryFill(int pool, uint8_t* placement)
{
    uint8_t items[PC_RANDO_LOCATION_COUNT];
    int itemCount = 0;
    int i, j;

    /* The items to place; the others stay where they are */
    for (i = 0; i < PC_RANDO_LOCATION_COUNT; i++)
    {
        if (PcRandoLocationShuffled(i, pool))
        {
            items[itemCount++] = gPcRandoLocations[i].item;
            placement[i] = 0xFF;
        }
        else
        {
            placement[i] = gPcRandoLocations[i].item;
        }
    }

    /* Random order, abilities first: they have the fewest places that work */
    for (i = itemCount - 1; i > 0; i--)
    {
        j = PcRandoRange(i + 1);
        uint8_t swap = items[i];
        items[i] = items[j];
        items[j] = swap;
    }
    for (i = 0, j = 0; i < itemCount; i++)
    {
        if (!PC_RANDO_ITEM_IS_TANK(items[i]))
        {
            uint8_t swap = items[i];
            items[i] = items[j];
            items[j++] = swap;
        }
    }

    for (i = 0; i < itemCount; i++)
    {
        int keys[PC_RANDO_KEY_COUNT];
        uint8_t reachable[PC_RANDO_NODE_COUNT];
        int candidates[PC_RANDO_LOCATION_COUNT];
        int candidateCount = 0;

        /* Assume every item still to place is owned */
        memset(keys, 0, sizeof(keys));
        for (j = i + 1; j < itemCount; j++)
            keys[items[j]]++;
        PcRandoSearch(placement, keys, reachable);

        for (j = 0; j < PC_RANDO_LOCATION_COUNT; j++)
        {
            if (placement[j] == 0xFF && reachable[gPcRandoLocations[j].node] &&
                PcRandoLocationAccepts(j, items[i], pool))
                candidates[candidateCount++] = j;
        }
        if (candidateCount == 0)
            return 0;

        placement[candidates[PcRandoRange(candidateCount)]] = items[i];
    }

    return PcRandoIsBeatable(placement);
}

int PcRandoGenerate(uint32_t seed, int pool, uint8_t placement[PC_RANDO_LOCATION_COUNT])
{
    int attempt;

    if (pool < 0 || pool >= PC_RANDO_POOL_COUNT)
        pool = PC_RANDO_POOL_ALL;

    /* A fill can corner itself; the next attempt continues the same random numbers */
    PcRandoSeed(seed);
    for (attempt = 0; attempt < 100; attempt++)
    {
        if (PcRandoTryFill(pool, placement))
            return 1;
    }

    /* Should not happen: the original placement */
    for (attempt = 0; attempt < PC_RANDO_LOCATION_COUNT; attempt++)
        placement[attempt] = gPcRandoLocations[attempt].item;
    return 0;
}

void PcRandoPrintSpoiler(uint32_t seed, int pool, const uint8_t placement[PC_RANDO_LOCATION_COUNT])
{
    int i;

    if (!getenv("MZM_RANDO_SPOILER"))
        return;

    fprintf(stderr, "randomizer seed %u, pool %d\n", (unsigned)seed, pool);
    for (i = 0; i < PC_RANDO_LOCATION_COUNT; i++)
        fprintf(stderr, "  %2d %-28s area %d room %2d map %2d,%2d <- %s\n", i, gPcRandoLocations[i].name,
            gPcRandoLocations[i].area, gPcRandoLocations[i].room, gPcRandoLocations[i].mapX,
            gPcRandoLocations[i].mapY, gPcRandoKeyNames[placement[i]]);
}

void PcRandoTraceBlock(int x, int y, int location, int item)
{
    if (getenv("MZM_RANDO_SPOILER"))
        fprintf(stderr, "room block %d,%d: location %d %s <- %s\n", x, y, location,
            gPcRandoLocations[location].name, gPcRandoKeyNames[item]);
}

void PcRandoTestOverride(uint8_t placement[PC_RANDO_LOCATION_COUNT])
{
    const char* force = getenv("MZM_RANDO_FORCE");
    int location, item, length;

    while (force && sscanf(force, "%d:%d%n", &location, &item, &length) == 2)
    {
        if (location >= 0 && location < PC_RANDO_LOCATION_COUNT && item >= 0 && item < PC_RANDO_ITEM_COUNT)
            placement[location] = (uint8_t)item;
        force += length;
        if (*force != ',')
            break;
        force++;
    }
}
