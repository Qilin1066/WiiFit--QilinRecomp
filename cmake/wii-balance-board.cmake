# Extend the pinned SDL Wii driver (after cmake/wii-remote.cmake's IR camera)
# with the Wii Balance Board. The board is a Wii Remote to Bluetooth (Nintendo
# 057E:0306, "Nintendo RVL-WBC-01") whose extension identifies as 0402; SDL
# opens it as a remote with an unknown extension. Here it is named
# "Nintendo Wii Balance Board", its extension memory's calibration
# (A40020-A4003F and A40060-A4006F) is read once as the extension is
# identified, its reports are asked for in format 34 (buttons and 19
# extension bytes: the four sensors, the temperature and the battery need
# 11), and each report's sensors go to the host through the joystick's
# properties (qilin/host/wii_board.h), so the device is opened once.
function(board_replace before after)
    string(FIND "${wii_source}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "SDL Wii driver changed: review the Balance Board patch (${before})")
    endif()
    string(REPLACE "${before}" "${after}" wii_source "${wii_source}")
    set(wii_source "${wii_source}" PARENT_SCOPE)
endfunction()

board_replace("#include \"qilin/host/wii_ir.h\" // Qilin Wii IR support" [=[
#include "qilin/host/wii_ir.h" // Qilin Wii IR support
#include "qilin/host/wii_board.h" // Qilin Wii Balance Board support
]=])

board_replace([=[
    StickCalibrationData m_StickCalibrationData[6];
} SDL_DriverWii_Context;]=] [=[
    StickCalibrationData m_StickCalibrationData[6];
    // Qilin: a Wii Balance Board, its extension memory (A40000-A4006F) and its reports' count.
    bool m_bQilinBoard;
    bool m_bQilinBoardMemory;
    bool m_bQilinBoardMemorySent;
    Uint8 m_rgucQilinBoardMemory[QILIN_WII_BOARD_MEMORY];
    Uint32 m_unQilinBoardReports;
    Uint64 m_ulQilinBoardRetry;
    unsigned m_unQilinBoardTries;
} SDL_DriverWii_Context;]=])

board_replace("static EWiiExtensionControllerType ReadExtensionControllerType(SDL_HIDAPI_Device *device)\n{" [=[
// Qilin: the board's calibration, 16 bytes a read (A40020, A40030, A40060), each tried
// three times: one lost reply (Bluetooth just connected, a status report in between) left the
// board connected but never usable, as nothing read it again.
static void QilinReadBoardMemory(SDL_DriverWii_Context *ctx)
{
    static const Uint16 blocks[] = { 0x20, 0x30, 0x60 };
    unsigned i;
    ctx->m_bQilinBoardMemory = false;
    for (i = 0; i < SDL_arraysize(blocks); ++i) {
        const Uint8 *r = ctx->m_rgucReadBuffer;
        int n;
        int attempt;
        bool read = false;
        for (attempt = 0; attempt < 3 && !read; ++attempt) {
            read = ReadRegister(ctx, 0xA40000 | blocks[i], 16, true) && r[0] == k_eWiiInputReportIDs_ReadMemory &&
                   (r[3] & 0x0F) == 0 && r[4] == 0x00 && r[5] == blocks[i];
        }
        if (!read) {
            // (Said the first time and the last: it's asked again every two seconds, for a minute.)
            if (ctx->m_unQilinBoardTries == 0 || ctx->m_unQilinBoardTries == 30) {
                SDL_Log("Wii Balance Board: reading its calibration at %06X failed%s", 0xA40000 | blocks[i],
                        ctx->m_unQilinBoardTries ? ": no more tries (turn the board off and connect it again)" : "; trying again");
            }
            ++ctx->m_unQilinBoardTries;
            return;
        }
        n = (r[3] >> 4) + 1;
        if (n != 16) {  // (a short reply: the rest of the block was left zero, and taken as read)
            ++ctx->m_unQilinBoardTries;
            return;
        }
        if (blocks[i] + n > QILIN_WII_BOARD_MEMORY) {
            return;
        }
        SDL_memcpy(ctx->m_rgucQilinBoardMemory + blocks[i], r + 6, n);
    }
    {
        // The calibration's own CRC-32 (A4003C): over the 24 bytes of readings, then A40020, A40021,
        // A40060 and A40061, as Wii Fit checks it. A read that came back intact but wrong was handed
        // over, and the game waited at its board check for good: it's read again (taken as it is at
        // the last try, for a board whose sum is its own).
        const Uint8 *m = ctx->m_rgucQilinBoardMemory;
        Uint8 bytes[28];
        Uint32 c = 0xFFFFFFFFu, stored;
        int k, b;
        SDL_memcpy(bytes, m + 0x24, 24);
        bytes[24] = m[0x20], bytes[25] = m[0x21], bytes[26] = m[0x60], bytes[27] = m[0x61];
        for (k = 0; k < 28; ++k) {
            c ^= bytes[k];
            for (b = 0; b < 8; ++b) {
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
        }
        c = ~c;
        stored = ((Uint32)m[0x3C] << 24) | ((Uint32)m[0x3D] << 16) | ((Uint32)m[0x3E] << 8) | m[0x3F];
        if (stored != c) {
            if (ctx->m_unQilinBoardTries < 30) {
                if (ctx->m_unQilinBoardTries == 0) {
                    SDL_Log("Wii Balance Board: its calibration's checksum doesn't match; reading it again");
                }
                ++ctx->m_unQilinBoardTries;
                return;
            }
            SDL_Log("Wii Balance Board: its calibration's checksum still doesn't match: taken as it is");
        }
    }
    ctx->m_bQilinBoardMemory = true;
    if (ctx->m_unQilinBoardTries) {
        SDL_Log("Wii Balance Board: its calibration read at the %u%s try", ctx->m_unQilinBoardTries + 1,
                ctx->m_unQilinBoardTries == 1 ? "nd" : ctx->m_unQilinBoardTries == 2 ? "rd" : "th");
    }
}

static EWiiExtensionControllerType ReadExtensionControllerType(SDL_HIDAPI_Device *device)
{]=])

board_replace([=[
            eExtensionControllerType = GetExtensionType(extension);
]=] [=[
            eExtensionControllerType = GetExtensionType(extension);
            ctx->m_bQilinBoard = extension == QILIN_WII_BOARD_EXTENSION;
            if (ctx->m_bQilinBoard) {
                QilinReadBoardMemory(ctx);
            }
]=])

board_replace([=[
    default:
        HIDAPI_SetDeviceName(device, "Nintendo Wii Remote with Unknown Extension");]=] [=[
    default:
        HIDAPI_SetDeviceName(device, ctx->m_bQilinBoard ? QILIN_WII_BOARD_NAME : "Nintendo Wii Remote with Unknown Extension");]=])

board_replace("static EWiiInputReportIDs GetButtonPacketType(SDL_DriverWii_Context *ctx)\n{" [=[
static EWiiInputReportIDs GetButtonPacketType(SDL_DriverWii_Context *ctx)
{
    if (ctx->m_bQilinBoard) {
        return k_eWiiInputReportIDs_ButtonData4; // Qilin: the board's 11 bytes
    }]=])

board_replace("static void HandleButtonData(SDL_DriverWii_Context *ctx, SDL_Joystick *joystick, WiiButtonData *data)\n{" [=[
// Qilin: a board's report into its joystick's properties (qilin/host/wii_board.h).
static void QilinSendBoard(SDL_DriverWii_Context *ctx, SDL_Joystick *joystick, const WiiButtonData *data)
{
    const SDL_PropertiesID props = SDL_GetJoystickProperties(joystick);
    if (!props) {
        return;
    }
    if (ctx->m_bQilinBoardMemory && !ctx->m_bQilinBoardMemorySent) {
        char hex[QILIN_WII_BOARD_MEMORY * 2 + 1];
        qilin_wii_board_hex(ctx->m_rgucQilinBoardMemory, hex);
        ctx->m_bQilinBoardMemorySent = SDL_SetStringProperty(props, QILIN_WII_BOARD_PROP_MEMORY, hex);
    }
    if (data->ucNExtensionBytes >= QILIN_WII_BOARD_REPORT_BYTES) {
        SDL_SetNumberProperty(props, QILIN_WII_BOARD_PROP_PRESS, (Sint64)qilin_wii_board_pack_press(data->rgucExtension));
        SDL_SetNumberProperty(props, QILIN_WII_BOARD_PROP_STATUS,
                              (Sint64)qilin_wii_board_pack_status(data->rgucExtension, data->rgucBaseButtons, ++ctx->m_unQilinBoardReports));
    }
}

static void HandleButtonData(SDL_DriverWii_Context *ctx, SDL_Joystick *joystick, WiiButtonData *data)
{
    if (ctx->m_bQilinBoard) {
        QilinSendBoard(ctx, joystick, data);
    }]=])

# A calibration that couldn't be read as the board connected (a reply lost, the link still settling) is
# asked for again every two seconds, for a minute: the board stayed simulated until turned off and on.
board_replace([=[
    if (now >= (ctx->m_ulLastInput + INPUT_WAIT_TIMEOUT_MS)) {]=] [=[
    if (joystick && ctx->m_bQilinBoard && !ctx->m_bQilinBoardMemory && ctx->m_unQilinBoardTries <= 30 &&
        now >= ctx->m_ulQilinBoardRetry) {
        ctx->m_ulQilinBoardRetry = now + 2000;
        QilinReadBoardMemory(ctx);
        ctx->m_ulLastInput = SDL_GetTicks(); // (the reads' replies were input)
    }
    if (now >= (ctx->m_ulLastInput + INPUT_WAIT_TIMEOUT_MS)) {]=])

# Written only where it changed, so that configuring again compiles nothing again.
set(wii_before "")
if(EXISTS "${wii_copy}")
    file(READ "${wii_copy}" wii_before)
endif()
if(NOT wii_before STREQUAL wii_source)
    file(WRITE "${wii_copy}" "${wii_source}")
endif()

# The copy in the place of SDL's own file. (Without HIDAPI, on iPadOS, SDL compiles neither.)
get_target_property(wii_sources SDL3-static SOURCES)
string(REGEX REPLACE "[^;]*/joystick/hidapi/SDL_hidapi_wii\\.c" "${wii_copy}" wii_with_copy "${wii_sources}")
if(NOT wii_with_copy STREQUAL wii_sources)
    set_property(TARGET SDL3-static PROPERTY SOURCES "${wii_with_copy}")
    # (It names SDL's headers from where the original lies.)
    set_property(SOURCE "${wii_copy}" TARGET_DIRECTORY SDL3-static
                 PROPERTY INCLUDE_DIRECTORIES "${sdl3_SOURCE_DIR}/src/joystick/hidapi")
elseif(SDL_HIDAPI)
    message(FATAL_ERROR "SDL no longer compiles SDL_hidapi_wii.c: review the IR camera and Balance Board patches")
endif()
