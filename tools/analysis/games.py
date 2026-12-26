"""The games this project lifts (Wii Fit and Wii Fit Plus), and the family's three
Wii games whose code is the reference for them, for the scripts in tools/analysis.

Each entry: the build (disc ID, revision, title, main.dol's SHA-256, as in
recomp/src/dol.cpp), where the decompilation's symbols and splits for exactly
that build are in third_party/ (None: no decomp), the plan file, and the name
of the game's own code in the library tables. Disc paths are the player's:
pass --dol to the scripts.
"""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

GAMES = {
    "sports": dict(id="RSPE01", revision=1, title="Wii Sports (USA)",
                   sha256="dd68fe55d6c3d558ecb5a648457ca050dda9c1f6e403c02626017c729a575354",
                   decomp=os.path.join(ROOT, "third_party", "ogws", "RSPE01_01"), game="Game: Wii Sports (RPSports)",
                   text_data=((0x80006420, 0x800064A4), (0x800064B0, 0x800064C8))),
    "play": dict(id="RHAE01", revision=1, title="Wii Play (USA)",
                 sha256="ef8a9e3069168ac2f6f664ab5258a320dd4b748ff46d0f6142435801c1d49447",
                 decomp=os.path.join(ROOT, "third_party", "rhae", "RHAE01_01"), game="Game: Wii Play (RPParty)",
                 text_data=((0x80006420, 0x800064A4), (0x800064B0, 0x800064C8))),
    "resort": dict(id="RZTE01", revision=1, title="Wii Sports Resort (USA)",
                   sha256="95d273a31ebe1ef50fd1a1b847f75082525db970195126305dc967c119d8890e",
                   decomp=None, game="Game: Wii Sports Resort",
                   text_data=((0x80004380, 0x800043B0), (0x80006624, 0x800066A8), (0x800066B4, 0x800066CC))),
    "fit": dict(id="RFNE01", revision=1, title="Wii Fit (USA)",
                sha256="ba637709e823aef4aac5ee946d12c4a7784cf795cd06944e948609c825375acc",
                decomp=None, game="Game: Wii Fit",
                # __init_data's tables in .init: __rom_copy_info, then __bss_init_info right after it.
                text_data=((0x80006420, 0x800064A4), (0x800064A4, 0x800064BC)),
                # What the evidence can't tell: the content library (CNT, over ARC, DVD and ESP) between
                # Bluetooth and DB, and the e-ticket calls (ESP) linked after WPAD, before HBM.
                names={0x8010EB6C: "CNT_8010EB6C", 0x8010EC8C: "CNT_8010EC8C",
                       0x8015AAFC: "ESP_8015AAFC", 0x8015AC2C: "ESP_ReadContentFile",
                       0x8015ACCC: "ESP_SeekContentFile", 0x8015B360: "ESP_8015B360"},
                # Small helpers inside replaced libraries that only touch memory: lifted.
                plan_ranges=((0x8010EB6C, 0x8010EDDC, "lift", "RVL/CNT (content files over ARC, DVD and ESP: pure code)"),
                             (0x80133C50, 0x80133C54, "lift", "revolution/os: OSVReport (a branch to MSL's vprintf)"),
                             (0x8013DFEC, 0x8013E004, "lift",
                              "revolution/os: the launch code's two words from low memory (8000318C, 80003190)"),
                             (0x80115EC4, 0x80115F4C, "lift",
                              "revolution/dvd: a disc ID made from its fields (memset, strncpy, two bytes)"))),
    "fitplus": dict(id="RFPE01", revision=0, title="Wii Fit Plus (USA)",
                    sha256="5a03d9e473053fbe76a245ef163a6ae1ff1e5bfbf29c6a89358bbdff66a71365",
                    decomp=None, game="Game: Wii Fit Plus",
                    # As Wii Sports Resort's (the same .init): a string, then the two tables.
                    text_data=((0x80004380, 0x800043B0), (0x80006624, 0x800066A8), (0x800066B4, 0x800066CC)),
                    # The end of the text is the game's: a 16-byte function there has IPCiProfAck's code.
                    game_ranges=((0x8067D868, 0x80688CC0),),
                    # As Wii Fit's: CNT between Bluetooth and DB, ESP after WPAD.
                    names={0x801674E0: "ESP_801674E0", 0x80167630: "ESP_ReadContentFile",
                           0x801676D0: "ESP_SeekContentFile", 0x80167D90: "ESP_80167D90"},
                    plan_ranges=((0x8011E050, 0x8011E6B8, "lift", "RVL/CNT (content files over ARC, DVD and ESP: pure code)"),
                                 (0x801455D0, 0x801455D4, "lift", "revolution/os: OSVReport (a branch to MSL's vprintf)"),
                                 (0x8014F710, 0x8014F72C, "lift",
                                  "revolution/os: the launch code's two words from low memory (8000318C, 80003190)"),
                                 (0x80125670, 0x801256F8, "lift",
                                  "revolution/dvd: a disc ID made from its fields (memset, strncpy, two bytes)"))),
    # Wii Fit (Korea), revision 0: the USA revision 1's program with NW4R and the game built a little differently
    # (fit/games/RFNK01.cpp); its plan is the USA build's, carried over.
    "fit_kor": dict(id="RFNK01", revision=0, title="Wii Fit (Korea)",
                    sha256="688b7008c773d6102fba7757283bc242dfa1d07079015cb88c9c1b2ae111c2f6",
                    decomp=None, like="fit", game="Game: Wii Fit",
                    text_data=((0x80006420, 0x800064A4), (0x800064A4, 0x800064BC))),
}
for key, g in GAMES.items():
    g["key"] = key
    g["plan"] = os.path.join(ROOT, "data", g["id"], "plan.tsv")


def game(key):
    if key not in GAMES:
        raise SystemExit(f"unknown game {key!r}: one of {', '.join(GAMES)}")
    return GAMES[key]
