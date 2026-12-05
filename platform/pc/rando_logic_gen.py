#!/usr/bin/env python3
"""
Converts the item logic of MZMR, the Metroid Zero Mission Randomizer by biospark with item
placement logic by Dragonfangs (https://github.com/biosp4rk/mzmr, MIT license, see
platform/pc/MZMR_LICENSE.txt), into platform/pc/pc_rando_logic.c.

    python3 platform/pc/rando_logic_gen.py <Item_Logic.lgc> <Location.cs> platform/pc/pc_rando_logic.c

Item_Logic.lgc (mzmr/Resources) is a graph: nodes joined by one-way connections. A node may
hold a requirement to enter it, an item location or an event (reaching it gives the event).
Location.cs (mzmr/Items) places each item location in the game: area, room and minimap tile.
"""
import json
import re
import sys

# Items, in the order of enum PcRandoItem (pc_rando.h), with their name in the logic
ITEMS = [
    ("ENERGY", "E-Tank"), ("MISSILE", "Missile"), ("SUPER", "Super Missile"), ("POWER", "Power Bombs"),
    ("LONG", "Long Beam"), ("CHARGE", "Charge Beam"), ("ICE", "Ice Beam"), ("WAVE", "Wave Beam"),
    ("PLASMA", "Plasma Beam"), ("BOMB", "Bombs"), ("VARIA", "Varia Suit"), ("GRAVITY", "Gravity Suit"),
    ("MORPH", "Morph"), ("SPEED", "Speed Booster"), ("HI", "Hi-Jump"), ("SCREW", "Screw Attack"),
    ("SPACE", "Space Jump"), ("GRIP", "Power Grip"),
]
# Location.cs names of the items
LOCATION_ITEMS = {
    "Energy": "ENERGY", "Missile": "MISSILE", "Super": "SUPER", "Power": "POWER", "Long": "LONG",
    "Charge": "CHARGE", "Ice": "ICE", "Wave": "WAVE", "Plasma": "PLASMA", "Bomb": "BOMB",
    "Varia": "VARIA", "Gravity": "GRAVITY", "Morph": "MORPH", "Speed": "SPEED", "Hi": "HI",
    "Screw": "SCREW", "Space": "SPACE", "Grip": "GRIP",
}

NODE_TYPES = {1: "PC_RANDO_NODE_PLAIN", 2: "PC_RANDO_NODE_REQUIREMENT", 3: "PC_RANDO_NODE_LOCATION",
              4: "PC_RANDO_NODE_EVENT"}


def c_name(name):
    return re.sub(r"[^A-Z0-9]+", "_", name.upper()).strip("_")


def main():
    logic = json.load(open(sys.argv[1], encoding="utf-8-sig"))
    location_src = open(sys.argv[2], encoding="utf-8-sig").read()
    out_path = sys.argv[3]

    # Keys: the items, then the events, the settings and the custom keys (made of other keys)
    key_names = {}
    for group in logic["BasicKeys"].values():
        for key in group.values():
            key_names[key["Id"]] = key["Name"]
    keys = []
    by_name = {name: key_id for key_id, name in key_names.items()}
    for _, name in ITEMS:
        keys.append(("ITEM_" + c_name(name), by_name[name]))
    for group in ("Event", "Setting"):
        for key in logic["BasicKeys"][group].values():
            keys.append((group.upper() + "_" + c_name(key["Name"]), key["Id"]))
    for key in logic["CustomKeys"].values():
        key_names[key["Id"]] = key["Name"]
        keys.append(("CUSTOM_" + c_name(key["Name"]), key["Id"]))
    key_index = {key_id: i for i, (_, key_id) in enumerate(keys)}
    assert len(keys) == len(key_names), "a key of the logic has no group"

    # Requirements, flattened: a group points to the list of its children in child_list
    reqs = []

    def flatten(req):
        if "myKeyId" in req:
            op = "PC_RANDO_REQ_NOT_KEY" if req.get("isInverted") else "PC_RANDO_REQ_KEY"
            reqs.append((op, req.get("myRepeatCount", 1), key_index[req["myKeyId"]]))
            return len(reqs) - 1
        children = req.get("myRequirements", [])
        index = len(reqs)
        op = "PC_RANDO_REQ_AND" if req.get("myType", 0) == 0 else "PC_RANDO_REQ_OR"
        reqs.append([op, len(children), 0])
        # The children's indexes go in the child list
        child_indexes = [flatten(child) for child in children]
        reqs[index][2] = len(child_list)
        child_list.extend(child_indexes)
        reqs[index] = tuple(reqs[index])
        return index

    child_list = []
    custom_reqs = []
    for name, key_id in keys:
        if name.startswith("CUSTOM_"):
            custom_reqs.append(flatten(logic["CustomKeys"][key_id]["myRequirement"]))

    nodes = logic["Nodes"]
    node_index = {node["id"]: i for i, node in enumerate(nodes)}

    # Locations, in the order of Location.cs (their numbers)
    locations = []
    for block in re.findall(r"new Location\s*\{(.*?)\};", location_src, re.S):
        fields = dict((k, v.strip()) for k, v in re.findall(r"(\w+)\s*=\s*([^,\n]+)", block))
        locations.append({
            "name": fields["LogicName"].strip('"'),
            "area": int(fields["Area"], 0),
            "room": int(fields["Room"], 0),
            "mapX": int(fields["MinimapX"], 0),
            "mapY": int(fields["MinimapY"], 0),
            "item": LOCATION_ITEMS[fields["OrigItem"].replace("ItemType.", "")],
            "bg1": int(fields["BG1Offset"], 0) != 0,
        })
    location_index = {loc["name"]: i for i, loc in enumerate(locations)}
    assert len(locations) == 100

    node_rows = []
    edges = []
    start = None
    finish = None
    for node in nodes:
        node_type = node["myNodeType"]
        arg = 0
        req = "PC_RANDO_NO_REQ"
        if node_type == 2:
            req = str(flatten(node["myRequirement"]))
        elif node_type == 3:
            arg = location_index[node["myRandomKeyIdentifier"]]
            locations[arg]["node"] = node_index[node["id"]]
        elif node_type == 4:
            arg = key_index[node["myKeyId"]]
            if key_names[node["myKeyId"]] == "Game start":
                start = node_index[node["id"]]
            if key_names[node["myKeyId"]] == "Game finish":
                finish = node_index[node["id"]]
        node_rows.append((NODE_TYPES[node_type], arg, req, len(edges), len(node["myConnectionIds"])))
        edges.extend(node_index[c] for c in node["myConnectionIds"])
    assert all("node" in loc for loc in locations)

    with open(out_path, "w", newline="\n") as f:
        f.write("/*\n * Item logic of the randomizer: generated by platform/pc/rando_logic_gen.py, do not edit.\n"
                " *\n * Converted from the item logic of MZMR, the Metroid Zero Mission Randomizer by biospark,\n"
                " * item placement logic by Dragonfangs: https://github.com/biosp4rk/mzmr\n"
                " * MIT license, see platform/pc/MZMR_LICENSE.txt\n */\n")
        f.write('#include "pc_rando.h"\n\n')
        f.write("const char* const gPcRandoKeyNames[PC_RANDO_KEY_COUNT] = {\n")
        for name, key_id in keys:
            f.write('    "%s",\n' % key_names[key_id])
        f.write("};\n\n")
        f.write("const uint16_t gPcRandoCustomKeyReqs[PC_RANDO_CUSTOM_KEY_COUNT] = { %s };\n\n"
                % ", ".join(str(r) for r in custom_reqs))
        f.write("const struct PcRandoReq gPcRandoReqs[%d] = {\n" % len(reqs))
        for op, count, arg in reqs:
            f.write("    { %s, %d, %d },\n" % (op, count, arg))
        f.write("};\n\n")
        f.write("const uint16_t gPcRandoReqChildren[%d] = {\n" % len(child_list))
        for i in range(0, len(child_list), 16):
            f.write("    %s,\n" % ", ".join(str(c) for c in child_list[i:i + 16]))
        f.write("};\n\n")
        f.write("const struct PcRandoNode gPcRandoNodes[PC_RANDO_NODE_COUNT] = {\n")
        for row in node_rows:
            f.write("    { %s, %d, %s, %d, %d },\n" % row)
        f.write("};\n\n")
        f.write("const uint16_t gPcRandoEdges[%d] = {\n" % len(edges))
        for i in range(0, len(edges), 16):
            f.write("    %s,\n" % ", ".join(str(e) for e in edges[i:i + 16]))
        f.write("};\n\n")
        f.write("const struct PcRandoLocation gPcRandoLocations[PC_RANDO_LOCATION_COUNT] = {\n")
        for loc in locations:
            f.write('    { "%s", %d, 0x%02X, %d, %d, PC_RANDO_ITEM_%s, %d, %d },\n'
                    % (loc["name"], loc["area"], loc["room"], loc["mapX"], loc["mapY"], loc["item"],
                       0 if loc["bg1"] or loc["item"] not in ("ENERGY", "MISSILE", "SUPER", "POWER") else 1,
                       loc["node"]))
        f.write("};\n\n")
        f.write("const uint16_t gPcRandoStartNode = %d;\nconst uint16_t gPcRandoFinishNode = %d;\n" % (start, finish))

    # The key enum, to paste in pc_rando.h when the logic changes
    with open(out_path.replace(".c", "_keys.h"), "w", newline="\n") as f:
        f.write("/* Generated by platform/pc/rando_logic_gen.py, do not edit */\n")
        f.write("#ifndef PC_RANDO_LOGIC_KEYS_H\n#define PC_RANDO_LOGIC_KEYS_H\n\nenum PcRandoKey {\n")
        for name, _ in keys:
            f.write("    PC_RANDO_KEY_%s,\n" % name)
        f.write("    PC_RANDO_KEY_COUNT\n};\n\n")
        f.write("#define PC_RANDO_FIRST_CUSTOM_KEY PC_RANDO_KEY_%s\n" % next(n for n, _ in keys if n.startswith("CUSTOM_")))
        f.write("#define PC_RANDO_CUSTOM_KEY_COUNT %d\n" % len(custom_reqs))
        f.write("#define PC_RANDO_NODE_COUNT %d\n" % len(nodes))
        f.write("\n#endif /* PC_RANDO_LOGIC_KEYS_H */\n")
    print("%d keys, %d requirements, %d nodes, %d edges, %d locations" % (len(keys), len(reqs), len(nodes), len(edges), len(locations)))


if __name__ == "__main__":
    main()
