#!/usr/bin/env python3
"""Write fit/src/sdk_symbols.inc: where each SDK function and variable the
runtime replaces or reads sits in Wii Fit's (RFNE01 rev 1) and Wii Fit Plus's
(RFPE01) main.dol.

The references are the family's two mapped Wii games: Wii Sports (RSPE01 rev 1,
its SDK of 2006/07, from the ogws symbol map, CC0) and Wii Sports Resort
(RZTE01 rev 1, the 2009 SDK, by matching and reading its code), whose addresses
are in tools/analysis/sports_sdk_symbols.tsv and resort_sdk_symbols.tsv. Wii
Fit links the SDK of August to December 2007, between the two; Wii Fit Plus
links Resort's own 2009 builds (all but WPAD, KPAD, HBM and RFL, which are a
few weeks apart).

For each game, every function of each reference (its list from `qilin cfg
--json`) is matched against the game's code with the relocated fields masked
out (branch targets, the low halves of addresses, small-data offsets): a
pattern found exactly once is that function, and a function next to a matched
one is checked where the distance from it says. A second pass aligns the
functions between two found ones, the reference's in order against the game's
in order, each pair scored by how alike their masked code is (equal, or at
least 60% the same instructions in order, at sizes within a third of each
other). The nearer reference is asked first (Wii Sports for Wii Fit, Resort
for Wii Fit Plus); an exact match beats an aligned one; two exact matches that
disagree are reported and neither kept. What matching can't find is in the
game's READ table, found by reading its code; each must start a function and
must agree with what exact matching finds. What isn't found is 0 in the table.

Variables come from the code that uses them (see VARIABLES below).

  python tools/analysis/sdk_symbols.py --sports <disc>/sys/main.dol --sports-cfg <cfg.json> \\
      --resort <disc>/sys/main.dol --resort-cfg <cfg.json> \\
      --fit <disc>/sys/main.dol --fit-cfg <cfg.json> --fitplus <disc>/sys/main.dol --fitplus-cfg <cfg.json>
      [-o fit/src/sdk_symbols.inc]
"""
import argparse
import bisect
import difflib
import json
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent

# The functions the runtime replaces or calls (fit/src/*.cpp), by their SDK names.
FUNCTIONS = """
DBInit OSInit OSRegisterVersion OSGetConsoleType InitializeUART WriteUARTN __TRK_write_console OSPanic
OSSetErrorHandler PPCSync PPCHalt PPCMfhid2 PPCMthid2 PPCMfwpar PPCMtwpar OSDisableInterrupts OSEnableInterrupts
OSRestoreInterrupts DCEnable DCInvalidateRange DCFlushRange DCStoreRange DCFlushRangeNoSync DCStoreRangeNoSync
DCZeroRange ICInvalidateRange ICFlashInvalidate ICEnable OSGetPhysicalMem2Size OSGetConsoleSimulatedMem1Size
OSGetConsoleSimulatedMem2Size OSSetResetCallback OSSetPowerCallback LCEnable LCDisable LCLoadBlocks LCStoreBlocks
LCStoreData LCQueueLength LCQueueWait __OSSetInterruptHandler __OSGetInterruptHandler __OSMaskInterrupts
__OSUnmaskInterrupts OSSetCurrentContext OSClearContext OSRegisterShutdownFunction OSGetTime OSGetTick
OSTicksToCalendarTime NETGetUniversalCalendar OSCalendarTimeToTicks OSReturnToMenu OSReturnToDataManager OSShutdownSystem OSRestart
OSGetResetCode OSGetFontEncode OSInitFont OSGetFontTexture OSGetFontWidth
OSGetMEM1ArenaLo OSGetMEM1ArenaHi OSGetMEM2ArenaLo OSGetMEM2ArenaHi __OSThreadInit
OSGetCurrentThread OSCreateThread OSResumeThread OSSuspendThread OSYieldThread OSExitThread OSCancelThread
OSJoinThread OSDetachThread OSIsThreadTerminated OSSetThreadPriority OSGetThreadPriority OSSetSwitchThreadCallback
OSSleepThread OSWakeupThread OSInitThreadQueue OSSleepTicks OSInitMutex OSLockMutex OSUnlockMutex OSTryLockMutex
OSInitCond OSWaitCond OSSignalCond OSInitMessageQueue OSSendMessage OSReceiveMessage OSJamMessage OSCreateAlarm
OSSetAlarm OSSetPeriodicAlarm OSCancelAlarm OSSetAlarmUserData OSGetAlarmUserData
DVDInit DVDConvertPathToEntrynum DVDFastOpen DVDOpen DVDClose DVDReadPrio DVDReadAsyncPrio DVDCancel
DVDCancelAsync DVDGetCommandBlockStatus DVDGetDriveStatus DVDSetAutoInvalidation DVDChangeDir DVDGetCurrentDir
NANDInit NANDCreate NANDPrivateCreate NANDPrivateCreateAsync NANDCreateAsync NANDDelete NANDPrivateDelete
NANDDeleteAsync NANDPrivateDeleteAsync NANDRead NANDReadAsync NANDWrite NANDWriteAsync NANDSeek NANDSeekAsync
NANDCreateDir NANDPrivateCreateDir NANDCreateDirAsync NANDPrivateCreateDirAsync NANDMove NANDGetLength
NANDGetLengthAsync NANDSetUserData NANDGetUserData NANDOpen NANDPrivateOpen NANDOpenAsync NANDPrivateOpenAsync
NANDClose NANDCloseAsync NANDSafeOpen NANDSafeClose NANDPrivateSafeOpenAsync NANDSafeCloseAsync NANDChangeDir
NANDChangeDirAsync NANDGetCurrentDir NANDGetHomeDir NANDGetType NANDPrivateGetTypeAsync NANDCheck NANDCheckAsync
NANDInitBanner NANDGetStatus NANDPrivateGetStatusAsync
SCInit SCCheckStatus SCGetAspectRatio SCGetEuRgb60Mode SCGetLanguage SCGetProgressiveMode SCGetSoundMode
SCGetProductArea SCGetDisplayOffsetH SCGetIdleMode SCGetScreenSaverMode SCGetCounterBias SCGetBtDpdSensibility
SCGetWpadMotorMode SCSetWpadMotorMode SCGetWpadSensorBarPosition SCGetWpadSpeakerVolume SCSetWpadSpeakerVolume
SCGetBtDeviceInfoArray SCSetBtDeviceInfoArray SCFlushAsync
VIInit VISetPreRetraceCallback VISetPostRetraceCallback VIWaitForRetrace VIConfigure VIFlush VISetNextFrameBuffer
VIGetCurrentFrameBuffer VISetBlack VIGetRetraceCount VIGetTvFormat VIGetScanMode VIGetDTVStatus VISetTrapFilter
VIResetDimmingCount VIEnableDimming
NWC24OpenLib NWC24CloseLib NWC24GetMyUserId NWC24InitMsgObj NWC24SetMsgToId NWC24SetMsgText NWC24SetMsgFaceData
NWC24SetMsgAltName NWC24SetMsgMBNoReply NWC24SetMsgMBRegDate NWC24CommitMsg NWC24SuspendScheduler
NWC24ResumeScheduler NWC24IsMsgLibOpened
SIGetType ESP_ReadContentFile ESP_SeekContentFile PADControlMotor DVDCheckDiskAsync OSExecl
WPADInit WPADStartSimpleSync WPADStopSimpleSync WPADStartFastSimpleSync WPADSetSimpleSyncCallback
WPADRegisterAllocator WPADGetStatus WPADGetRadioSensitivity WPADGetSensorBarPosition WPADGetAccGravityUnit
WPADDisconnect WPADProbe WPADSetSamplingCallback WPADSetConnectCallback WPADSetExtensionCallback WPADGetDataFormat
WPADSetDataFormat WPADGetInfoAsync WPADControlMotor WPADEnableMotor WPADIsMotorEnabled WPADSaveConfig WPADRead
WPADIsSpeakerEnabled WPADControlSpeaker WPADGetSpeakerVolume WPADSetSpeakerVolume WPADCanSendStreamData
WPADSendStreamData WPADGetDpdSensitivity WPADIsDpdEnabled WPADGetDpdFormat WPADControlDpd WPADControlBLC
WPADWriteExtReg WPADReadExtReg WPADIsUsedCallbackByKPAD WPADGetAddress WPADGetWorkMemorySize
WPADSetClearDeviceCallback WPADStartClearDevice WPADSetSensorBarPower WPADReadFaceData
WPADSetAutoSleepTime WPADiGetMplsStatus WPADiControlMpls WPADiGetMplsCalibration WPADSetCallbackByKPAD
SCGetMplsMoviePlay
""".split()

# Each game's functions that matching doesn't find, or finds wrongly, by reading its code:
# what each does, whom it calls and who calls it. A name with an underscore after the
# library's is no SDK name, but says what the function is.
READ = {
    "fit": {
        # OSReset.c: the two calls of __OSReturnToMenu (80139A48) with 0 and 1, each panicking
        # "OSReturnToMenu(): Falied to boot system menu." after it.
        "OSReturnToMenu": 0x80139B48, "OSReturnToDataManager": 0x80139B88,
        # WPAD's forwarders to WUD (8014E6A4-8014E6C4, each a lone `b`), by their targets' names in
        # the Rhythm Heaven Fever decomp's WUD (WUDStartSyncSimple ... WUDGetStatus).
        "WPADStartSimpleSync": 0x8014E6A4, "WPADStartFastSimpleSync": 0x8014E6A8, "WPADStopSimpleSync": 0x8014E6AC,
        "WPADStartClearDevice": 0x8014E6B0, "WPADSetSimpleSyncCallback": 0x8014E6B4,
        "WPADSetClearDeviceCallback": 0x8014E6B8, "WPADRegisterAllocator": 0x8014E6BC,
        "WPADGetWorkMemorySize": 0x8014E6C0, "WPADGetStatus": 0x8014E6C4,
        # NAND's creators by their calls to nandCreate (8012CF44) and nandCreateDir (8012D6E4) with
        # (..., async, private); NANDSafeCloseAsync is the two-instruction entry before nandSafeCloseAsync.
        "NANDPrivateCreate": 0x8012D0E0, "NANDPrivateCreateAsync": 0x8012D154,
        "NANDPrivateCreateDirAsync": 0x8012D810, "NANDSafeCloseAsync": 0x8012EAC8,
        # The content library's reads through ESP (CNT_8010EBE4 calls them).
        "ESP_ReadContentFile": 0x8015AC2C, "ESP_SeekContentFile": 0x8015ACCC,
        # The Balance Board's registers in the extension's memory: one byte at A40020-A40023 or
        # A400F1-A400F5, and the calibration at A40024-A4003F or A40050-A4006F, through WPAD's
        # register read (8015A9E0, address 04A400xx); -2 for anything else.
        "WPADGetBLReg": 0x801537DC, "WPADGetBLCalibration": 0x80153814,
        # "DVDPrepareDiskAsync(): You can't call this API from DVD application."; the next swaps an r13
        # flag under interrupts off.
        "DVDPrepareDiskAsync": 0x8011513C, "DVDSetAutoFatalMessaging": 0x8011601C,
        # WPAD's forwarders to WUD after the board's reads: whether a Balance Board is registered
        # (to WUD 800D95B4, which looks for a linked device named "Nintendo RVL-WBC" at 805A7AA8),
        # and the board's work area set (to WUD 800D5560, which keeps its argument; EGG 800B3910
        # passes it memory it has just allocated).
        "WPADIsRegisteredBLC": 0x80154234, "WPADRegisterBLCWorkarea": 0x80154238,
        # OSExecl(path, arg0, ..., NULL): its va_arg walk, then the shut-down for the next program
        # (RP 8028CAC8 calls it with a path, an argument and NULL).
        "OSExecl": 0x801352E0,
    },
    "fitplus": {
        # WPAD's five forwarders to WUD (8015C774-8015C784), by their targets.
        "WPADStartFastSimpleSync": 0x8015C774, "WPADStopSimpleSync": 0x8015C778,
        "WPADSetSimpleSyncCallback": 0x8015C77C, "WPADRegisterAllocator": 0x8015C780,
        "WPADGetWorkMemorySize": 0x8015C784,
        "ESP_ReadContentFile": 0x80167630, "ESP_SeekContentFile": 0x801676D0,
        # As Wii Fit's, each checking WUDIsLinkedWBC (800DF110) first; the reads go through 801673B8.
        "WPADGetBLReg": 0x80161660, "WPADGetBLCalibration": 0x801616F8,
        "DVDPrepareDiskAsync": 0x801247A0, "DVDSetAutoFatalMessaging": 0x801257D0,
        # The forwarder to WUD 800E5210, the same search for a linked "Nintendo RVL-WBC" as Wii Fit's.
        "WPADIsRegisteredBLC": 0x80161F78,
        # Its CNT walks the disc's file table itself (8011E050): the table's place, kept by DVDInit
        # (one load from r13-21412).
        "DVDGetFSTLocation": 0x8011F920,
        # KPAD's channel set-up asks MotionPlus's state (stored into its +0x559): a channel's byte
        # +0x8CB when its +0x838 is set, under interrupts off; Wii Sports Resort's KPAD calls
        # WPADiGetMplsStatus (800242E0) at the same point.
        "WPADiGetMplsStatus": 0x8016033C,
        "OSExecl": 0x80146CF0,
    },
}

# Variables: (name, function, how). "pair:N": the Nth address built by a lis/addi pair
# in the function, in the order the pairs complete. "pair-after:WORD:N": the same,
# counting from the instruction WORD. "sda": the first r13-relative access in it.
VARIABLES = [
    ("DefaultThread", "__OSThreadInit", "pair:0"),
    ("_stack_addr", "__OSThreadInit", "pair:1"),   # the main stack's top (its OSThread's stackBase)
    ("_stack_end", "__OSThreadInit", "pair:2"),    # its end
    ("__ArenaLo", "OSInit", "pair-after:8064310C:0"),  # MEM1's arena start with no debugger
    ("__OSArenaLo", "OSGetMEM1ArenaLo", "sda"),
    ("__OSArenaHi", "OSGetMEM1ArenaHi", "sda"),
    ("s_mem2ArenaLo", "OSGetMEM2ArenaLo", "sda"),
    ("s_mem2ArenaHi", "OSGetMEM2ArenaHi", "sda"),
]

GAMES = [("fit", "RFNE01", "Wii Fit (RFNE01 rev 1)", ("sports", "resort")),
         ("fitplus", "RFPE01", "Wii Fit Plus (RFPE01 rev 0)", ("resort", "sports"))]


class Dol:
    def __init__(self, path):
        self.raw = pathlib.Path(path).read_bytes()
        h = self.raw
        offs = struct.unpack(">18I", h[0:72])
        addrs = struct.unpack(">18I", h[72:144])
        sizes = struct.unpack(">18I", h[144:216])
        self.sections = [(addrs[i], sizes[i], offs[i], i < 7) for i in range(18) if sizes[i]]
        # r13 as __init_registers sets it: its first lis r13 / ori r13, in .init
        self.sda = 0
        a, s, o, t = self.sections[0]
        for i in range(o, o + s - 4, 4):
            w, lo = struct.unpack(">II", h[i:i + 8])
            if w >> 16 == 0x3DA0 and lo >> 16 == 0x61AD:
                self.sda = ((w & 0xFFFF) << 16) | (lo & 0xFFFF)
                break

    def read(self, addr, n):
        for a, s, o, t in self.sections:
            if a <= addr and addr + n <= a + s:
                return self.raw[o + addr - a:o + addr - a + n]
        return None

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack(">I", b)[0] if b else None

    def text(self):
        return [(a, s, o) for a, s, o, t in self.sections if t]


def mask_word(w):
    op = w >> 26
    ra = (w >> 16) & 31
    if op == 18:
        return w & 0xFC000003
    if op in (12, 13, 14, 15, 24, 25):
        return w if op == 14 and ra == 0 else w & 0xFFFF0000
    if 32 <= op <= 55:
        return w if ra == 1 else w & 0xFFFF0000
    if op in (56, 57, 60, 61):
        return w if ra == 1 else w & 0xFFFFF000
    return w


def masked(blob):
    n = len(blob) // 4
    return struct.pack(">%dI" % n, *[mask_word(w) for w in struct.unpack(">%dI" % n, blob[:n * 4])])


def match(funcs, ref, dol):
    """name -> address in `dol`, for the functions found."""
    texts = [(a, masked(dol.raw[o:o + s])) for a, s, o in dol.text()]

    def find_all(pat):
        hits = []
        for a, blob in texts:
            i = blob.find(pat)
            while i >= 0:
                if i % 4 == 0:
                    hits.append(a + i)
                i = blob.find(pat, i + 4)
        return hits

    def at(addr, n):
        b = dol.read(addr, n)
        return masked(b) if b and len(b) == n else None

    pats, found = {}, {}
    for a, size, name, o in funcs:
        b = ref.read(a, size)
        if not b or size < 4:
            continue
        pats[a] = masked(b)
        if size >= 16:
            hits = find_all(pats[a])
            if len(hits) == 1:
                found[a] = hits[0]
    changed = True
    while changed:
        changed = False
        for i, (a, size, name, o) in enumerate(funcs):
            if a in found or a not in pats:
                continue
            for j in (i - 1, i + 1):
                if 0 <= j < len(funcs) and funcs[j][0] in found and funcs[j][3] == o:
                    guess = found[funcs[j][0]] + (a - funcs[j][0])
                    if at(guess, size) == pats[a]:
                        found[a] = guess
                        changed = True
                        break
    names = {}
    for a, size, name, o in funcs:
        if a in found and name not in names:
            names[name] = found[a]
    return names


def align(funcs, ref, dol, cfg, found):
    """More of `found` (name -> address in `dol`): between each two functions found, Wii
    Sports' functions in order aligned against `dol`'s (cfg: qilin cfg --json), by
    how alike their masked code is. Rounds until nothing more is found."""
    rfuncs = sorted((int(f["start"], 16), int(f["end"], 16)) for f in cfg["functions"])
    rstarts = [a for a, e in rfuncs]
    sfuncs = [(a, size) for a, size, name, o in funcs]
    sstarts = [a for a, s in sfuncs]

    def words(d, a, n):
        b = d.read(a, n) or b""
        k = len(b) // 4
        w = [mask_word(x) for x in struct.unpack(">%dI" % k, b[:k * 4])]
        while w and w[-1] == 0:  # the padding to the next function
            w.pop()
        return tuple(w)

    def alike(x, y):
        if not x or not y:
            return 0.0
        if x == y:
            return 1.0
        if not 0.75 <= len(y) / len(x) <= 4 / 3:
            return 0.0
        return difflib.SequenceMatcher(None, x, y, autojunk=False).ratio()

    by_addr = {a: found[name] for a, size, name, o in funcs if name in found}
    while True:
        anchors = sorted(by_addr.items())
        new = {}
        for (a0, r0), (a1, r1) in zip(anchors, anchors[1:]):
            if not r0 < r1 or r1 - r0 > 0x8000 or a1 - a0 > 0x8000:
                continue
            s = [f for f in sfuncs[bisect.bisect_right(sstarts, a0):bisect.bisect_left(sstarts, a1)] if f[0] not in by_addr]
            r = [(a, e - a) for a, e in rfuncs[bisect.bisect_right(rstarts, r0):bisect.bisect_left(rstarts, r1)]]
            if not s or not r or len(s) * len(r) > 4000:
                continue
            sw = [words(ref, a, n) for a, n in s]
            rw = [words(dol, a, n) for a, n in r]
            best = [[0.0] * (len(r) + 1) for _ in range(len(s) + 1)]
            move = [[0] * (len(r) + 1) for _ in range(len(s) + 1)]
            for i in range(1, len(s) + 1):
                for j in range(1, len(r) + 1):
                    options = [(best[i - 1][j], 1), (best[i][j - 1], 2)]
                    score = alike(sw[i - 1], rw[j - 1])
                    if score >= 0.6:
                        options.append((best[i - 1][j - 1] + score, 3))
                    best[i][j], move[i][j] = max(options)
            i, j = len(s), len(r)
            while i and j:
                if move[i][j] == 3:
                    new[s[i - 1][0]] = r[j - 1][0]
                    i, j = i - 1, j - 1
                elif move[i][j] == 1:
                    i -= 1
                else:
                    j -= 1
        if not new:
            break
        by_addr.update(new)
    for a, size, name, o in funcs:
        if a in by_addr and name not in found:
            found[name] = by_addr[a]
    return found


def branch_target(dol, a):
    """A thunk's target: the function at `a` is a lone `b` (with padding after it), else None."""
    w = dol.u32(a)
    if w is None or w >> 26 != 18 or w & 3:
        return None
    off = w & 0x03FFFFFC
    return (a + (off - 0x04000000 if off & 0x02000000 else off)) & 0xFFFFFFFF


def variable(dol, start, how):
    """Evaluate a recipe on the function at `start`."""
    hi = {}
    pairs = []
    counting = not how.startswith("pair-after:")
    if how.startswith("pair-after:"):
        _, word, n = how.split(":")
        word, n = int(word, 16), int(n)
    elif how.startswith("pair:"):
        n = int(how.split(":")[1])
    for a in range(start, start + 0x800, 4):
        w = dol.u32(a)
        if w is None or w == 0x4E800020:  # blr: the function's end
            break
        op, rd, ra, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
        simm = imm - 0x10000 if imm & 0x8000 else imm
        if how == "sda" and 32 <= op <= 47 and ra == 13:
            return (dol.sda + simm) & 0xFFFFFFFF
        if not counting:
            counting = w == word
            continue
        if op == 15 and ra == 0:
            hi[rd] = imm << 16
        elif op == 14 and ra in hi and ra != 0:
            pairs.append((hi.pop(ra) + simm) & 0xFFFFFFFF)
            if len(pairs) > n:
                return pairs[n]
    return 0


def load_reference(path):
    names = []
    for line in pathlib.Path(path).read_text().splitlines():
        if line.startswith("#") or not line.strip():
            continue
        name, addr = line.split("\t")
        names.append((name, int(addr, 16)))
    return names


def find_in(game_dol, game_cfg, ref_dol, ref_cfg, reference):
    """(exact, all): name -> address in the game, from one reference."""
    named = {a: n for n, a in reference if a}
    funcs = []
    for f in ref_cfg["functions"]:
        a, e = int(f["start"], 16), int(f["end"], 16)
        funcs.append((a, e - a, named.get(a, "f_%08X" % a), "all"))
    funcs.sort()
    exact = match(funcs, ref_dol, game_dol)
    found = align(funcs, ref_dol, game_dol, game_cfg, dict(exact))
    # Thunks (a lone `b`, as WPAD's forwarders to WUD): every one looks alike once the branch is
    # masked, so each is placed by its target instead: the game's thunk that branches to what the
    # reference's target matched; none, and the name isn't in the game.
    starts = {int(f["start"], 16) for f in game_cfg["functions"]}
    names_at = {a: n for a, size, n, o in funcs}
    thunks = {}
    for a in sorted(starts):
        t = branch_target(game_dol, a)
        if t is not None:
            thunks.setdefault(t, []).append(a)
    for a, size, name, o in funcs:
        t = branch_target(ref_dol, a) if size <= 0x10 else None
        if t is None or name not in found:
            continue
        target = found.get(names_at.get(t, ""))
        at = thunks.get(target, []) if target else []
        if len(at) == 1:
            found[name] = at[0]
            exact[name] = at[0]
        else:
            del found[name]
            exact.pop(name, None)
    keep = lambda d: {n: a for n, a in d.items() if not n.startswith("f_")}
    return keep(exact), keep(found)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for k in ("sports", "resort", "fit", "fitplus"):
        ap.add_argument("--" + k, required=True)
        ap.add_argument("--%s-cfg" % k, required=True, help="qilin cfg --json of its main.dol")
    ap.add_argument("-o", default=str(ROOT / "fit/src/sdk_symbols.inc"))
    args = ap.parse_args()
    v = vars(args)

    refs = {k: (Dol(v[k]), json.loads(pathlib.Path(v[k + "_cfg"]).read_text()),
                load_reference(ROOT / "tools/analysis" / ("%s_sdk_symbols.tsv" % k))) for k in ("sports", "resort")}
    var_names = {x[0] for x in VARIABLES}
    names = [n for n, a in refs["resort"][2] if n not in var_names]
    extra = sorted({n for g in READ.values() for n in g} - set(names))
    names += extra
    columns = []
    for key, gid, title, order in GAMES:
        dol, cfg = Dol(v[key]), json.loads(pathlib.Path(v[key + "_cfg"]).read_text())
        starts = {int(f["start"], 16) for f in cfg["functions"]}
        results = {r: find_in(dol, cfg, refs[r][0], refs[r][1], refs[r][2]) for r in order}
        found, exact = {}, {}
        for name in names:
            ex = {r: results[r][0][name] for r in order if name in results[r][0]}
            if len(set(ex.values())) > 1:
                print(f"{key}: {name}: the references disagree ({', '.join('%s %08X' % kv for kv in ex.items())}): dropped")
                continue
            if ex:
                found[name] = exact[name] = next(iter(ex.values()))
                continue
            for r in order:
                if name in results[r][1]:
                    found[name] = results[r][1][name]
                    break
        read = READ[key]
        for name, a in read.items():
            for other in [n for n, b in found.items() if b == a and n != name]:
                print(f"{key}: {other} at {a:08X} is {name}'s (READ): dropped")
                del found[other]
        claims = {}
        for name, a in found.items():
            claims.setdefault(a, []).append(name)
        for a, both in claims.items():
            if len(both) > 1:
                print(f"{key}: ambiguous: {' '.join(both)} at {a:08X}: dropped")
                for name in both:
                    del found[name]
        for name, a in read.items():
            if a and a not in starts:
                raise SystemExit(f"READ[{key}]: {name} at {a:08X} starts no function")
            # (Unless what exact matching found is another name's, by reading: functions whose code
            # differs only in a call's target, as NAND's creators of files and of directories.)
            if a and exact.get(name, a) != a and branch_target(dol, a) is None and exact[name] not in read.values():
                raise SystemExit(f"READ[{key}]: {name} at {a:08X}, but matching finds it at {exact[name]:08X}")
            if a:
                found[name] = a
            else:
                found.pop(name, None)
        col = {name: found.get(name, 0) for name in names}
        for var, fn, how in VARIABLES:
            start = found.get(fn, 0)
            col[var] = variable(dol, start, how) if start else 0
        missing = [n for n in names if not col[n]]
        print(f"{title}: {len(names) - len(missing)} of {len(names)} functions; not found: {' '.join(missing)}")
        columns.append(col)
    out = ["// Generated by tools/analysis/sdk_symbols.py: where each SDK function and variable the",
           "// runtime uses sits in each game, by matching Wii Sports' and Wii Sports Resort's SDK code",
           "// (tools/analysis/{sports,resort}_sdk_symbols.tsv) and by reading the game's code for what",
           "// that doesn't find. 0: not in that game, or not found.",
           "// name, " + ", ".join(t for k, i, t, o in GAMES)]
    for name in names + [x[0] for x in VARIABLES]:
        out.append('{"%s", {%s}},' % (name, ", ".join("0x%08Xu" % c[name] for c in columns)))
    pathlib.Path(args.o).write_text("\n".join(out) + "\n", newline="\n")


if __name__ == "__main__":
    main()
